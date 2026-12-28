// Computer usage, now playing and the sound visualiser. Three threads, each started only once it is wanted.
#include <winsock2.h> // before windows.h, for the network counters
#include <ws2ipdef.h>
#include "common.h"
#include "live.h"
#include <audioclient.h>
#include <cmath>
#include <inspectable.h>
#include <iphlpapi.h>
#include <mmdeviceapi.h>
#include <netioapi.h>
#include <pdh.h>
#include <pdhmsg.h>

static HWND notifyWindow;
static UINT notifyMessage;
static SRWLOCK lock = SRWLOCK_INIT;
static LiveWant want;
static Stats stats;
static Track track;
static BYTE wave[kWaveBars];
static bool musicPlaying;
static volatile LONG mediaCommand;
static HANDLE stopping, statsWake, musicWake, soundWake; // stopping stays set, the others wake one thread once
static HANDLE statsThread, musicThread, soundThread;

struct Locked { Locked() { AcquireSRWLockExclusive(&lock); } ~Locked() { ReleaseSRWLockExclusive(&lock); } };
static LiveWant wanted() { Locked l; return want; }
static void tell(LiveNews n) { PostMessageW(notifyWindow, notifyMessage, n, 0); }
// Sleeps until woken, or until the time is up. Returns false when the program is ending.
static bool rest(HANDLE wake, DWORD ms) {
    HANDLE h[2] = {stopping, wake};
    return WaitForMultipleObjects(2, h, FALSE, ms) != WAIT_OBJECT_0;
}

// ---------------------------------------------------------------- CPU, RAM, GPU and network

static ULONGLONG number(const FILETIME& f) { return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; }

struct CpuReader {
    ULONGLONG idle = 0, total = 0;
    int read() {
        FILETIME i, k, u;
        if (!GetSystemTimes(&i, &k, &u)) return -1;
        ULONGLONG ni = number(i), nt = number(k) + number(u); // kernel time includes idle time
        ULONGLONG di = ni - idle, dt = nt - total;
        bool first = !total;
        idle = ni;
        total = nt;
        return first || !dt ? -1 : (int)std::min(100.0, std::max(0.0, 100.0 * (1 - (double)di / dt)) + 0.5);
    }
};

// Bytes through the real network cards. Virtual ones (VPN, virtual machines) pass through a real one anyway.
struct NetReader {
    ULONGLONG in = 0, out = 0, at = 0;
    void read(double& down, double& up) {
        static auto getTable = libraryFunction<decltype(&GetIfTable2)>(L"iphlpapi.dll", "GetIfTable2");
        static auto freeTable = libraryFunction<decltype(&FreeMibTable)>(L"iphlpapi.dll", "FreeMibTable");
        MIB_IF_TABLE2* t = nullptr;
        down = up = 0;
        if (!getTable || !freeTable || getTable(&t) != NO_ERROR || !t) return;
        ULONGLONG ni = 0, no = 0, now = GetTickCount64();
        for (ULONG k = 0; k < t->NumEntries; k++) {
            const MIB_IF_ROW2& r = t->Table[k];
            auto& f = r.InterfaceAndOperStatusFlags;
            if (r.OperStatus != IfOperStatusUp || !f.HardwareInterface || f.FilterInterface) continue;
            ni += r.InOctets;
            no += r.OutOctets;
        }
        freeTable(t);
        double s = (now - at) / 1000.0;
        if (at && s > 0) { // a card that goes away makes the totals drop
            down = ni > in ? (ni - in) / s : 0;
            up = no > out ? (no - out) / s : 0;
        }
        in = ni; out = no; at = now;
    }
};

// The same counters Task Manager shows: every program's use is added up per engine, and the busiest engine counts.
struct GpuReader {
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER counter = nullptr;
    bool failed = false;
    std::vector<BYTE> buffer;
    int read() {
        static auto open = libraryFunction<decltype(&PdhOpenQueryW)>(L"pdh.dll", "PdhOpenQueryW");
        static auto add = libraryFunction<decltype(&PdhAddEnglishCounterW)>(L"pdh.dll", "PdhAddEnglishCounterW");
        static auto collect = libraryFunction<decltype(&PdhCollectQueryData)>(L"pdh.dll", "PdhCollectQueryData");
        static auto values = libraryFunction<decltype(&PdhGetFormattedCounterArrayW)>(L"pdh.dll", "PdhGetFormattedCounterArrayW");
        if (failed || !open || !add || !collect || !values) return -1;
        if (!query) {
            failed = open(nullptr, 0, &query) || add(query, L"\\GPU Engine(*)\\Utilization Percentage", 0, &counter);
            if (!failed) collect(query);
            return -1; // two readings are needed for a rate
        }
        if (collect(query)) return -1;
        DWORD size = 0, n = 0;
        if (values(counter, PDH_FMT_DOUBLE, &size, &n, nullptr) != (PDH_STATUS)PDH_MORE_DATA) return -1;
        buffer.resize(size);
        auto items = (PDH_FMT_COUNTERVALUE_ITEM_W*)buffer.data();
        if (values(counter, PDH_FMT_DOUBLE, &size, &n, items)) return -1;
        std::map<wstring, double> engines; // "pid_1234_luid_0x0_0x1_phys_0_eng_3_engtype_3D", without the program
        for (DWORD k = 0; k < n; k++) {
            if (items[k].FmtValue.CStatus || items[k].FmtValue.doubleValue <= 0) continue;
            const wchar_t* e = wcsstr(items[k].szName, L"luid_");
            if (e) engines[e] += items[k].FmtValue.doubleValue;
        }
        double most = 0;
        for (auto& e : engines) most = std::max(most, e.second);
        return (int)(std::min(100.0, most) + 0.5);
    }
    void close() {
        static auto closeQuery = libraryFunction<decltype(&PdhCloseQuery)>(L"pdh.dll", "PdhCloseQuery");
        if (query && closeQuery) closeQuery(query);
        query = nullptr;
    }
};

static DWORD WINAPI statsLoop(void*) {
    CpuReader cpu;
    NetReader net;
    GpuReader gpu;
    bool first = true;
    for (;;) {
        LiveWant w = wanted();
        if (w.paused || !(w.cpu || w.ram || w.gpu || w.net)) {
            first = true;
            cpu = {}; net = {}; gpu.close();
            if (!rest(statsWake, INFINITE)) return 0;
            continue;
        }
        Stats s;
        if (w.cpu) s.cpu = cpu.read();
        if (w.net) net.read(s.down, s.up);
        if (w.gpu) s.gpu = gpu.read(); else gpu.close();
        MEMORYSTATUSEX m = {sizeof m};
        if (w.ram && GlobalMemoryStatusEx(&m)) {
            s.ram = (int)m.dwMemoryLoad;
            s.ramTotal = (double)m.ullTotalPhys;
            s.ramUsed = s.ramTotal - (double)m.ullAvailPhys;
        }
        if (!first) {
            { Locked l; stats = s; }
            tell(newsStats);
        }
        if (!rest(statsWake, first ? 500 : w.statsMs)) return 0;
        first = false;
    }
}

// ---------------------------------------------------------------- now playing
// Windows keeps track of what any player is playing (the same source as the media keys and the lock screen).
// These are the parts of Windows.Media.Control used here, written out because not every toolchain ships them.
// The order of the functions is what matters; the ones that are not used only hold their place.

#define HOLD(n) virtual HRESULT STDMETHODCALLTYPE unused##n() = 0;
struct IEventHandler : IUnknown { virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable* sender, IInspectable* args) = 0; };
template <class T> struct IOperation : IInspectable {
    HOLD(1) HOLD(2)
    virtual HRESULT STDMETHODCALLTYPE GetResults(T* out) = 0;
};
struct IOperationInfo : IInspectable { // IAsyncInfo
    HOLD(1)
    virtual HRESULT STDMETHODCALLTYPE get_Status(int* s) = 0; // 0 = still running, 1 = done
    HOLD(3)
    virtual HRESULT STDMETHODCALLTYPE Cancel() = 0;
};
struct ICover : IInspectable { virtual HRESULT STDMETHODCALLTYPE OpenReadAsync(IOperation<IInspectable*>** o) = 0; };
struct ISongInfo : IInspectable { // ...SessionMediaProperties
    virtual HRESULT STDMETHODCALLTYPE get_Title(HSTRING* s) = 0;
    HOLD(1) HOLD(2)
    virtual HRESULT STDMETHODCALLTYPE get_Artist(HSTRING* s) = 0;
    HOLD(3) HOLD(4) HOLD(5) HOLD(6) HOLD(7)
    virtual HRESULT STDMETHODCALLTYPE get_Thumbnail(ICover** p) = 0;
};
struct IControlsInfo : IInspectable { // ...SessionPlaybackControls
    HOLD(1) HOLD(2) HOLD(3) HOLD(4) HOLD(5) HOLD(6)
    virtual HRESULT STDMETHODCALLTYPE get_IsNextEnabled(boolean* b) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsPreviousEnabled(boolean* b) = 0;
};
struct IPlaybackInfo : IInspectable { // ...SessionPlaybackInfo
    virtual HRESULT STDMETHODCALLTYPE get_Controls(IControlsInfo** c) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PlaybackStatus(int* s) = 0; // 0 = closed, 4 = playing
};
struct ISession : IInspectable { // GlobalSystemMediaTransportControlsSession
    virtual HRESULT STDMETHODCALLTYPE get_SourceAppUserModelId(HSTRING* s) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryGetMediaPropertiesAsync(IOperation<ISongInfo*>** o) = 0;
    HOLD(1)
    virtual HRESULT STDMETHODCALLTYPE GetPlaybackInfo(IPlaybackInfo** i) = 0;
    HOLD(2) HOLD(3) HOLD(4) HOLD(5) HOLD(6) HOLD(7)
    virtual HRESULT STDMETHODCALLTYPE TrySkipNextAsync(IInspectable** o) = 0;
    virtual HRESULT STDMETHODCALLTYPE TrySkipPreviousAsync(IInspectable** o) = 0;
    HOLD(8) HOLD(9)
    virtual HRESULT STDMETHODCALLTYPE TryTogglePlayPauseAsync(IInspectable** o) = 0;
    HOLD(10) HOLD(11) HOLD(12) HOLD(13) HOLD(14) HOLD(15)
    virtual HRESULT STDMETHODCALLTYPE add_PlaybackInfoChanged(IEventHandler* h, INT64* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PlaybackInfoChanged(INT64 token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_MediaPropertiesChanged(IEventHandler* h, INT64* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_MediaPropertiesChanged(INT64 token) = 0;
};
struct ISessionManager : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetCurrentSession(ISession** s) = 0;
    HOLD(1)
    virtual HRESULT STDMETHODCALLTYPE add_CurrentSessionChanged(IEventHandler* h, INT64* token) = 0;
};
struct ISessionManagerStatics : IInspectable { virtual HRESULT STDMETHODCALLTYPE RequestAsync(IOperation<ISessionManager*>** o) = 0; };

static const GUID kStatics = {0x2050c4ee, 0x11a0, 0x57de, {0xae, 0xd7, 0xc9, 0x7c, 0x70, 0x33, 0x82, 0x45}};
static const GUID kAsyncInfo = {0x00000036, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID kAgile = {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};
// The ids of the three kinds of handler, worked out from their type names the way Windows defines it.
static const GUID kSessionHandler = {0x228bd0ed, 0x1fa2, 0x5e9b, {0xa6, 0xec, 0x42, 0x56, 0x61, 0x73, 0x10, 0x3b}};
static const GUID kPlaybackHandler = {0x2bdf1426, 0xd41f, 0x5896, {0x89, 0x7f, 0xef, 0xc0, 0xb0, 0xfa, 0x73, 0x92}};
static const GUID kSongHandler = {0x0f2ce2b7, 0xafa7, 0x5ed0, {0x8c, 0xb6, 0x8c, 0x40, 0xcf, 0x9b, 0x3a, 0x5f}};

static volatile LONG songChanged;
struct Handler : IEventHandler { // wakes the music thread, nothing else. Lives as long as the program.
    const GUID& id;
    bool song;
    Handler(const GUID& i, bool s) : id(i), song(s) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, void** o) override {
        bool ok = IsEqualGUID(r, IID_IUnknown) || IsEqualGUID(r, kAgile) || IsEqualGUID(r, id);
        *o = ok ? this : nullptr;
        return ok ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE Invoke(IInspectable*, IInspectable*) override {
        if (song) InterlockedExchange(&songChanged, 1);
        SetEvent(musicWake);
        return S_OK;
    }
};
static Handler onSession(kSessionHandler, true), onPlayback(kPlaybackHandler, false), onSong(kSongHandler, true);

static wstring takeString(HSTRING h) {
    static auto raw = libraryFunction<PCWSTR(WINAPI*)(HSTRING, UINT32*)>(L"combase.dll", "WindowsGetStringRawBuffer");
    static auto drop = libraryFunction<HRESULT(WINAPI*)(HSTRING)>(L"combase.dll", "WindowsDeleteString");
    if (!h || !raw || !drop) return L"";
    UINT32 n = 0;
    PCWSTR p = raw(h, &n);
    wstring s(p, n);
    drop(h);
    return s;
}
// Waits up to three seconds for a Windows answer. A player that hangs must not hang this thread for good.
template <class T> static bool finish(IOperation<T>* o, T* out) {
    Com<IOperationInfo> info;
    if (!o || FAILED(o->QueryInterface(kAsyncInfo, (void**)info.put()))) return false;
    int s = 0;
    for (int k = 0; k < 300; k++) {
        if (FAILED(info->get_Status(&s)) || s) break;
        if (WaitForSingleObject(stopping, k < 20 ? 2 : 10) == WAIT_OBJECT_0) return false;
    }
    if (!s) info->Cancel();
    return s == 1 && SUCCEEDED(o->GetResults(out)) && *out;
}
static std::vector<BYTE> readPicture(ICover* p) {
    std::vector<BYTE> all;
    Com<IOperation<IInspectable*>> o;
    Com<IInspectable> random;
    Com<IStream> s;
    static auto toStream = libraryFunction<HRESULT(WINAPI*)(IUnknown*, REFIID, void**)>(L"shcore.dll", "CreateStreamOverRandomAccessStream");
    if (!p || !toStream || FAILED(p->OpenReadAsync(o.put())) || !finish(o.p, random.put())) return all;
    if (FAILED(toStream(random, IID_IStream, (void**)s.put()))) return all;
    BYTE part[16384];
    ULONG n = 0;
    while (all.size() < (4u << 20) && SUCCEEDED(s->Read(part, sizeof part, &n)) && n) all.insert(all.end(), part, part + n);
    return all;
}
static bool openManager(Com<ISessionManager>& m) {
#ifdef FLOATBAR_FAKE_MUSIC // test builds only
    extern IUnknown* fakeMusic();
    Com<ISessionManagerStatics> f;
    f.p = (ISessionManagerStatics*)fakeMusic();
#else
    auto init = libraryFunction<HRESULT(WINAPI*)(int)>(L"combase.dll", "RoInitialize");
    auto make = libraryFunction<HRESULT(WINAPI*)(PCWSTR, UINT32, HSTRING*)>(L"combase.dll", "WindowsCreateString");
    auto get = libraryFunction<HRESULT(WINAPI*)(HSTRING, REFIID, void**)>(L"combase.dll", "RoGetActivationFactory");
    if (!init || !make || !get || FAILED(init(1))) return false; // 1 = multithreaded
    const wchar_t name[] = L"Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager";
    HSTRING h = nullptr;
    Com<ISessionManagerStatics> f;
    if (FAILED(make(name, ARRAYSIZE(name) - 1, &h))) return false;
    HRESULT r = get(h, kStatics, (void**)f.put());
    takeString(h);
    if (FAILED(r)) return false;
#endif
    Com<IOperation<ISessionManager*>> o;
    return SUCCEEDED(f->RequestAsync(o.put())) && finish(o.p, m.put());
}

static DWORD WINAPI musicLoop(void*) {
    Com<ISessionManager> manager;
    while (!openManager(manager)) if (!rest(musicWake, 60000)) return 0;
    INT64 token = 0, playbackToken = 0, songToken = 0;
    manager->add_CurrentSessionChanged(&onSession, &token);
    Com<ISession> session;
    Track t;
    unsigned artId = 0;
    bool artWanted = false;
    songChanged = 1;
    for (;;) {
        LiveWant w = wanted();
        if (!w.track && !w.wave) {
            if (!rest(musicWake, INFINITE)) return 0;
            continue;
        }
        Com<ISession> now;
        manager->GetCurrentSession(now.put());
        if (now.p != session.p) {
            if (session) { session->remove_PlaybackInfoChanged(playbackToken); session->remove_MediaPropertiesChanged(songToken); }
            session = now;
            if (session) { session->add_PlaybackInfoChanged(&onPlayback, &playbackToken); session->add_MediaPropertiesChanged(&onSong, &songToken); }
            songChanged = 1;
        }
        LONG command = InterlockedExchange(&mediaCommand, mediaNone);
        if (session && command) {
            Com<IInspectable> o;
            if (command == mediaPlayPause) session->TryTogglePlayPauseAsync(o.put());
            else if (command == mediaNext) session->TrySkipNextAsync(o.put());
            else session->TrySkipPreviousAsync(o.put());
        }
        Track n;
        Com<IPlaybackInfo> info;
        int status = 0;
        if (session && SUCCEEDED(session->GetPlaybackInfo(info.put())) && info && SUCCEEDED(info->get_PlaybackStatus(&status)) && status) {
            Com<IControlsInfo> c;
            boolean prev = 0, next = 0;
            if (SUCCEEDED(info->get_Controls(c.put())) && c) { c->get_IsPreviousEnabled(&prev); c->get_IsNextEnabled(&next); }
            n = t;
            n.present = true;
            n.playing = status == 4;
            n.canPrev = prev;
            n.canNext = next;
            bool changed = InterlockedExchange(&songChanged, 0) || w.art != artWanted;
            Com<IOperation<ISongInfo*>> o;
            Com<ISongInfo> song;
            if (SUCCEEDED(session->TryGetMediaPropertiesAsync(o.put())) && finish(o.p, song.put())) {
                HSTRING h = nullptr;
                if (SUCCEEDED(session->get_SourceAppUserModelId(&h))) n.app = takeString(h);
                h = nullptr;
                n.title = SUCCEEDED(song->get_Title(&h)) ? takeString(h) : L"";
                h = nullptr;
                n.artist = SUCCEEDED(song->get_Artist(&h)) ? takeString(h) : L"";
                if (changed || n.title != t.title || n.artist != t.artist) {
                    artWanted = w.art;
                    Com<ICover> p;
                    std::vector<BYTE> art;
                    if (w.art && SUCCEEDED(song->get_Thumbnail(p.put()))) art = readPicture(p);
                    if (art != n.art) { n.art = std::move(art); n.artId = ++artId; }
                }
            }
            if (n.title.empty() && n.artist.empty()) n.present = false; // a player with nothing loaded
        }
        bool differs = n.present != t.present || n.playing != t.playing || n.canPrev != t.canPrev || n.canNext != t.canNext ||
                       n.title != t.title || n.artist != t.artist || n.artId != t.artId || n.app != t.app;
        t = n;
        if (differs) {
            { Locked l; track = t; musicPlaying = t.present && t.playing; }
            SetEvent(soundWake);
            tell(newsTrack);
        }
        // Windows reports changes as they happen. The slow check is there in case a player's report goes missing.
        if (!rest(musicWake, w.paused ? 60000 : 10000)) return 0;
    }
}

// ---------------------------------------------------------------- the visualiser
// Listens to the sound going to the speakers. It is turned into bar heights straight away and never kept.

const int kSamples = 2048;

static void spectrum(const float* ring, int at, float rate, float* level) {
    static float re[kSamples], im[kSamples];
    for (int i = 0; i < kSamples; i++) {
        re[i] = ring[(at + i) % kSamples] * (0.5f - 0.5f * std::cos(6.2831853f * i / kSamples));
        im[i] = 0;
    }
    for (int i = 1, j = 0; i < kSamples; i++) {
        int bit = kSamples >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(re[i], re[j]);
    }
    for (int len = 2; len <= kSamples; len <<= 1) {
        float wr = std::cos(6.2831853f / len), wi = -std::sin(6.2831853f / len);
        for (int i = 0; i < kSamples; i += len) {
            float cr = 1, ci = 0;
            for (int k = 0; k < len / 2; k++) {
                int a = i + k, b = a + len / 2;
                float xr = re[b] * cr - im[b] * ci, xi = re[b] * ci + im[b] * cr;
                re[b] = re[a] - xr; im[b] = im[a] - xi;
                re[a] += xr; im[a] += xi;
                float t = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = t;
            }
        }
    }
    float from = 45; // each bar covers a wider range than the one before, as the ear does
    const float ratio = std::pow(14000.f / from, 1.f / kWaveBars);
    for (int b = 0; b < kWaveBars; b++, from *= ratio) {
        int lo = std::max(1, (int)(from * kSamples / rate)), hi = std::max(lo + 1, (int)(from * ratio * kSamples / rate));
        float peak = 0;
        for (int k = lo; k < hi && k < kSamples / 2; k++) peak = std::max(peak, re[k] * re[k] + im[k] * im[k]);
        float db = 10 * std::log10(peak * 16 / ((float)kSamples * kSamples) + 1e-12f) + b * 1.7f; // high notes are quieter
        level[b] = std::min(1.f, std::max(0.f, (db + 58) / 52));
    }
}

struct SoundReader {
    Com<IMMDeviceEnumerator> devices;
    Com<IAudioClient> client;
    Com<IAudioCaptureClient> capture;
    wstring device;
    int channels = 0, bits = 0;
    bool isFloat = false;
    float rate = 48000, ring[kSamples] = {};
    int at = 0;

    wstring defaultDevice(Com<IMMDevice>& d) {
        LPWSTR id = nullptr;
        if (!devices) CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)devices.put());
        if (!devices || FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, d.put())) || FAILED(d->GetId(&id))) return L"";
        wstring s = id;
        CoTaskMemFree(id);
        return s;
    }
    bool open() {
        close();
        Com<IMMDevice> d;
        device = defaultDevice(d);
        WAVEFORMATEX* f = nullptr;
        if (device.empty() || FAILED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)client.put())) ||
            FAILED(client->GetMixFormat(&f))) return false;
        channels = f->nChannels;
        rate = (float)f->nSamplesPerSec;
        bits = f->wBitsPerSample;
        WORD tag = f->wFormatTag == WAVE_FORMAT_EXTENSIBLE ? (WORD)((WAVEFORMATEXTENSIBLE*)f)->SubFormat.Data1 : f->wFormatTag;
        isFloat = tag == 3;
        bool ok = channels > 0 && (isFloat ? bits == 32 : tag == 1 && bits == 16) &&
                  SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 4000000, 0, f, nullptr)) &&
                  SUCCEEDED(client->GetService(__uuidof(IAudioCaptureClient), (void**)capture.put())) && SUCCEEDED(client->Start());
        CoTaskMemFree(f);
        if (!ok) close();
        return ok;
    }
    void close() {
        if (client) client->Stop();
        capture = {};
        client = {};
        memset(ring, 0, sizeof ring);
    }
    bool read(bool& heard) { // false = the device has gone
        UINT32 n = 0;
        heard = false;
        HRESULT r;
        while (SUCCEEDED(r = capture->GetNextPacketSize(&n)) && n) {
            BYTE* p = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            if (FAILED(r = capture->GetBuffer(&p, &frames, &flags, nullptr, nullptr))) break;
            if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
                heard = true;
                for (UINT32 i = frames > (UINT32)kSamples ? frames - kSamples : 0; i < frames; i++) {
                    float v = 0;
                    for (int c = 0; c < channels && c < 2; c++)
                        v += isFloat ? ((float*)p)[i * channels + c] : ((short*)p)[i * channels + c] / 32768.f;
                    ring[at] = v / std::min(2, channels);
                    at = (at + 1) % kSamples;
                }
            }
            capture->ReleaseBuffer(frames);
        }
        return SUCCEEDED(r);
    }
};

static DWORD WINAPI soundLoop(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    static SoundReader sound; // static because of its size
    float shown[kWaveBars] = {};
    ULONGLONG checked = 0;
    for (;;) {
        LiveWant w = wanted();
        bool on;
        { Locked l; on = w.wave && !w.paused && musicPlaying; }
        if (on && !sound.capture && !sound.open()) {
            if (!rest(soundWake, 5000)) return 0;
            continue;
        }
        bool heard = false;
        if (on) {
            ULONGLONG now = GetTickCount64();
            Com<IMMDevice> d;
            if (now - checked > 3000) { // follow the user to other speakers or headphones
                checked = now;
                if (sound.defaultDevice(d) != sound.device) { sound.close(); continue; }
            }
            if (!sound.read(heard)) { sound.close(); if (!rest(soundWake, 500)) return 0; continue; }
        } else if (sound.capture) sound.close();
        float level[kWaveBars] = {};
        if (heard) spectrum(sound.ring, sound.at, sound.rate, level);
        BYTE next[kWaveBars];
        float fall = 2.2f / w.waveFps;
        bool moving = false;
        for (int b = 0; b < kWaveBars; b++) {
            shown[b] = on ? std::max(level[b], shown[b] - fall) : 0;
            next[b] = (BYTE)(shown[b] * 24 + 0.5f);
            if (next[b]) moving = true;
        }
        bool differs;
        { Locked l; differs = memcmp(wave, next, sizeof next) != 0; memcpy(wave, next, sizeof next); }
        if (differs) tell(newsWave);
        // During silence, look only a few times a second.
        if (!rest(soundWake, !on ? INFINITE : moving || heard ? 1000 / w.waveFps : 200)) return 0;
    }
}

// ---------------------------------------------------------------- called by the bar

void liveStart(HWND h, UINT m) {
    notifyWindow = h;
    notifyMessage = m;
    stopping = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    for (HANDLE* e : {&statsWake, &musicWake, &soundWake}) *e = CreateEventW(nullptr, FALSE, FALSE, nullptr);
}
void liveWant(const LiveWant& w) {
    {
        Locked l;
        if (!memcmp(&want, &w, sizeof w)) return;
        want = w;
    }
    auto run = [](HANDLE& t, LPTHREAD_START_ROUTINE f) { if (!t) t = CreateThread(nullptr, 256 << 10, f, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr); };
    if (!w.paused && (w.cpu || w.ram || w.gpu || w.net)) run(statsThread, statsLoop);
    if (w.track || w.wave) run(musicThread, musicLoop);
    if (w.wave) run(soundThread, soundLoop);
    for (HANDLE e : {statsWake, musicWake, soundWake}) SetEvent(e);
}
Stats liveStats() { Locked l; return stats; }
Track liveTrack() { Locked l; return track; }
void liveWave(BYTE* levels) { Locked l; memcpy(levels, wave, sizeof wave); }
void liveMedia(MediaCommand c) { InterlockedExchange(&mediaCommand, c); SetEvent(musicWake); }
bool liveStop() {
    if (!stopping) return true;
    SetEvent(stopping);
    std::vector<HANDLE> all;
    for (HANDLE t : {statsThread, musicThread, soundThread}) if (t) all.push_back(t);
    return all.empty() || WaitForMultipleObjects((DWORD)all.size(), all.data(), TRUE, 1500) != WAIT_TIMEOUT;
}
