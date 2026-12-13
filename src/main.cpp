// PixelWard: an OLED screen saver for Windows with per-monitor selection.
// Black, starfield, bouncing clock or a custom image/GIF is drawn on idle. It is not a lock screen.
#define NOMINMAX
#define _CRT_SECURE_NO_WARNINGS
#define UNICODE
#define _UNICODE
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <dwmapi.h>
#include <shobjidl.h>
using std::min;
using std::max;
#include <gdiplus.h>
#include "version.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

using namespace Gdiplus;

enum { WM_TRAY = WM_APP + 1, WM_SHOW = WM_APP + 2, WM_TOGGLE = WM_APP + 3,
       WM_CHECKED = WM_APP + 4, WM_DOWNLOADED = WM_APP + 5 };
static const wchar_t* STYLES[] = {L"Black", L"Starfield", L"Clock", L"Custom"};

// ---------------------------------------------------------------- configuration
struct Cfg {
    int idle = 300, style = 0, brightness = 50;
    bool drift = true, media = true, startup = false, debug = false;
    std::wstring image, hotkey = L"Ctrl+Alt+O";
    std::vector<std::wstring> off;   // device names of monitors without the saver
};
static Cfg g;
static HINSTANCE hInst;
static HWND hMain, hSettings;
static bool debugLog;
static std::wstring home;

static std::wstring Dir() {
    if (!home.empty()) return home;
    wchar_t env[MAX_PATH];
    if (GetEnvironmentVariableW(L"PIXELWARD_HOME", env, MAX_PATH) && env[0]) home = env;
    else {
        PWSTR roaming = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) {
            home = std::wstring(roaming) + L"\\PixelWard";
            CoTaskMemFree(roaming);
        }
    }
    CreateDirectoryW(home.c_str(), nullptr);
    return home;
}
static std::wstring IniPath() { return Dir() + L"\\settings.ini"; }

static void Log(const char* fmt, ...) {
    if (!debugLog) return;
    char text[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    SYSTEMTIME t;
    GetLocalTime(&t);
    FILE* f = _wfopen((Dir() + L"\\pixelward.log").c_str(), L"ab");
    if (f) {
        fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d %s\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, text);
        fclose(f);
    }
}

struct Mon { std::wstring name; RECT rc; std::wstring label; };
static std::vector<Mon> Monitors() {
    std::vector<Mon> list;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM p) -> BOOL {
        MONITORINFOEXW info{};
        info.cbSize = sizeof info;
        if (GetMonitorInfoW(m, &info)) {
            DISPLAY_DEVICEW device = {sizeof device};
            std::wstring label = EnumDisplayDevicesW(info.szDevice, 0, &device, 0) && device.DeviceString[0] ? device.DeviceString : info.szDevice;
            label += L" (" + std::to_wstring(info.rcMonitor.right - info.rcMonitor.left) + L"x" +
                     std::to_wstring(info.rcMonitor.bottom - info.rcMonitor.top) + L")";
            if (info.dwFlags & MONITORINFOF_PRIMARY) label += L" [Primary]";
            ((std::vector<Mon>*)p)->push_back({info.szDevice, info.rcMonitor, label});
        }
        return TRUE;
    }, (LPARAM)&list);
    return list;
}
static bool Enabled(const Cfg& c, const std::wstring& device) {
    return std::find(c.off.begin(), c.off.end(), device) == c.off.end();
}

static std::wstring ReadString(const wchar_t* section, const wchar_t* key, const wchar_t* fallback) {
    std::vector<wchar_t> buffer(4096);
    GetPrivateProfileStringW(section, key, fallback, buffer.data(), (DWORD)buffer.size(), IniPath().c_str());
    return buffer.data();
}
static void LoadConfig(Cfg& c) {
    std::wstring ini = IniPath();
    c.idle = std::clamp((int)GetPrivateProfileIntW(L"saver", L"idleSeconds", 300, ini.c_str()), 5, 86400);
    c.style = std::clamp((int)GetPrivateProfileIntW(L"saver", L"style", 0, ini.c_str()), 0, 3);
    c.brightness = std::clamp((int)GetPrivateProfileIntW(L"saver", L"brightness", 50, ini.c_str()), 1, 100);
    c.drift = GetPrivateProfileIntW(L"saver", L"drift", 1, ini.c_str()) != 0;
    c.media = GetPrivateProfileIntW(L"saver", L"media", 1, ini.c_str()) != 0;
    c.startup = GetPrivateProfileIntW(L"saver", L"startup", 0, ini.c_str()) != 0;
    c.debug = GetPrivateProfileIntW(L"saver", L"debug", 0, ini.c_str()) != 0;
    c.image = ReadString(L"saver", L"image", L"");
    c.hotkey = ReadString(L"saver", L"hotkey", L"Ctrl+Alt+O");
    c.off.clear();
    for (const Mon& m : Monitors())
        if (!GetPrivateProfileIntW(L"monitors", m.name.c_str(), 1, ini.c_str())) c.off.push_back(m.name);
}
static bool SaveConfig(const Cfg& c) {
    std::wstring ini = IniPath();
    // The INI API stores ANSI unless the file already starts with a UTF-16 byte order mark.
    if (GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES) {
        HANDLE file = CreateFileW(ini.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            const BYTE bom[2] = {0xFF, 0xFE};
            DWORD written;
            WriteFile(file, bom, 2, &written, nullptr);
            CloseHandle(file);
        }
    }
    auto number = [&](const wchar_t* section, const wchar_t* key, int v) {
        return WritePrivateProfileStringW(section, key, std::to_wstring(v).c_str(), ini.c_str()) != 0;
    };
    bool ok = number(L"saver", L"idleSeconds", c.idle) && number(L"saver", L"style", c.style) &&
              number(L"saver", L"brightness", c.brightness) && number(L"saver", L"drift", c.drift) &&
              number(L"saver", L"media", c.media) && number(L"saver", L"startup", c.startup) && number(L"saver", L"debug", c.debug) &&
              WritePrivateProfileStringW(L"saver", L"image", c.image.c_str(), ini.c_str()) &&
              WritePrivateProfileStringW(L"saver", L"hotkey", c.hotkey.c_str(), ini.c_str());
    for (const Mon& m : Monitors()) ok = number(L"monitors", m.name.c_str(), Enabled(c, m.name)) && ok;
    return ok;
}

// ---------------------------------------------------------------- helpers
static bool ParseHotkey(const std::wstring& text, UINT* mods, UINT* vk) {
    *mods = 0;
    *vk = 0;
    if (text.empty()) return true;
    size_t start = 0;
    std::vector<std::wstring> parts;
    for (size_t i = 0; i <= text.size(); ++i)
        if (i == text.size() || text[i] == L'+') { parts.push_back(text.substr(start, i - start)); start = i + 1; }
    if (parts.size() < 2) return false;
    for (size_t i = 0; i + 1 < parts.size(); ++i) {
        if (!_wcsicmp(parts[i].c_str(), L"Ctrl")) *mods |= MOD_CONTROL;
        else if (!_wcsicmp(parts[i].c_str(), L"Alt")) *mods |= MOD_ALT;
        else if (!_wcsicmp(parts[i].c_str(), L"Shift")) *mods |= MOD_SHIFT;
        else if (!_wcsicmp(parts[i].c_str(), L"Win")) *mods |= MOD_WIN;
        else return false;
    }
    const std::wstring& key = parts.back();
    if (key.size() == 1 && key[0] < 128 && iswalnum(key[0])) *vk = towupper(key[0]);
    else if (key.size() >= 2 && key.size() <= 3 && (key[0] == L'F' || key[0] == L'f')) {
        int n = _wtoi(key.c_str() + 1);
        if (n < 1 || n > 24) return false;
        *vk = VK_F1 + n - 1;
    } else return false;
    return *mods != 0;
}

static std::string Sha256(const std::vector<BYTE>& data) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    BYTE digest[32];
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
              BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) >= 0 &&
              BCryptHashData(hash, (PUCHAR)data.data(), (ULONG)data.size(), 0) >= 0 &&
              BCryptFinishHash(hash, digest, sizeof digest, 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return "";
    std::string hex;
    for (BYTE b : digest) { char two[3]; sprintf_s(two, "%02x", b); hex += two; }
    return hex;
}

static bool ParseVersion(const std::string& text, int out[3]) {
    return sscanf_s(text.c_str(), "%d.%d.%d", &out[0], &out[1], &out[2]) == 3;
}

// ---------------------------------------------------------------- burn-in estimate
static std::wstring Estimate(Image& image, int brightness, bool drift, const std::vector<RECT>& screens) {
    GUID dimension = FrameDimensionTime;
    UINT count = image.GetFrameCount(&dimension);
    if (count == 0) { dimension = FrameDimensionPage; count = max(1u, image.GetFrameCount(&dimension)); }
    const UINT samples = min(count, 16u);
    const int N = 48;
    std::vector<std::vector<float>> frames;
    for (UINT i = 0; i < samples; ++i) {
        image.SelectActiveFrame(&dimension, i * count / samples);
        Bitmap thumb(N, N, PixelFormat32bppARGB);
        {
            Graphics canvas(&thumb);
            canvas.Clear(Color(255, 0, 0, 0));      // composite transparency over black, like the saver
            canvas.DrawImage(&image, Rect(0, 0, N, N));
        }
        BitmapData data;
        Rect all(0, 0, N, N);
        if (thumb.LockBits(&all, ImageLockModeRead, PixelFormat32bppARGB, &data) != Ok) return L"";
        std::vector<float> luma(N * N);
        for (int y = 0; y < N; ++y) {
            const BYTE* row = (const BYTE*)data.Scan0 + y * data.Stride;
            for (int x = 0; x < N; ++x)
                luma[y * N + x] = (.0722f * row[4 * x] + .7152f * row[4 * x + 1] + .2126f * row[4 * x + 2]) / 255;
        }
        thumb.UnlockBits(&data);
        frames.push_back(std::move(luma));
    }
    double ratio = (double)image.GetWidth() / max(1u, image.GetHeight()), coverage = 0;
    for (const RECT& r : screens) {
        double screen = (double)(r.right - r.left) / max(1L, r.bottom - r.top);
        coverage = max(coverage, min(ratio / screen, screen / ratio));
    }
    if (screens.empty()) coverage = 1;
    if (drift) coverage *= .81;
    const double factor = coverage / (N * N);
    std::vector<float> floorv(N * N, 1.f);
    double total = 0;
    for (auto& f : frames)
        for (int i = 0; i < N * N; ++i) { floorv[i] = min(floorv[i], f[i]); total += f[i]; }
    double still = 0;
    for (float v : floorv) still += v;
    still *= factor;
    double average = total * factor / frames.size();
    auto score = [&](int level) {
        double scale = level / 100.0, white = 0;
        for (float v : floorv) white += v * scale > .8;
        double value = (1.5 * still * scale + 2 * white * factor) * (drift ? .6 : 1) + .5 * average * scale;
        return min(100, (int)(100 * value + .5));
    };
    int result = score(brightness);
    std::wstring text = std::wstring(L"Burn-in risk: ") +
        (result < 25 ? L"Low" : result < 50 ? L"Moderate" : L"High") + L" (" + std::to_wstring(result) + L"/100)";
    if (result >= 25) {
        int suggested = 1;
        for (int b = brightness - 5; b > 0; b -= 5)
            if (score(b) < 25) { suggested = b; break; }
        text += L"\nTry " + std::to_wstring(suggested) + L"% brightness" + (drift ? L"." : L" or enable drift.");
    }
    return text;
}

// ---------------------------------------------------------------- media detection
static bool MediaPlaying() {
    static ULONGLONG checked;
    static bool last;
    ULONGLONG now = GetTickCount64();
    if (now - checked < 1000) return last;
    checked = now;
    last = false;
    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioMeterInformation* meter = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) &&
        SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) &&
        SUCCEEDED(device->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr, (void**)&meter))) {
        float peak = 0;
        if (SUCCEEDED(meter->GetPeakValue(&peak))) last = peak > .001f;   // post-mute: silence never blocks
    }
    if (meter) meter->Release();
    if (device) device->Release();
    if (enumerator) enumerator->Release();
    return last;
}

// ---------------------------------------------------------------- saver windows
static std::vector<HWND> savers;
static Cfg active;
static bool manual;
static ULONGLONG startTime;
static DWORD baseline;
struct Star { float x, y, speed; };
static std::vector<Star> stars;
static void RefreshTray();

// A loaded image or GIF with its frame timing. The saver and the settings preview each own one.
struct Pic {
    Image* img = nullptr;
    std::vector<UINT> delays;     // milliseconds per GIF frame
    UINT total = 0;
    GUID dim = FrameDimensionTime;
    std::wstring path;
    void Free() { delete img; img = nullptr; delays.clear(); total = 0; path.clear(); }
    bool Load(const std::wstring& p) {
        Free();
        path = p;
        if (p.empty()) return false;
        img = new Image(p.c_str());
        if (img->GetLastStatus() != Ok) { delete img; img = nullptr; return false; }
        UINT count = img->GetFrameCount(&dim);
        if (count > 1) {
            UINT size = img->GetPropertyItemSize(PropertyTagFrameDelay);
            std::vector<BYTE> raw(size);
            PropertyItem* item = (PropertyItem*)raw.data();
            if (size && img->GetPropertyItem(PropertyTagFrameDelay, size, item) == Ok) {
                for (UINT i = 0; i < count && (i + 1) * 4 <= item->length; ++i) {
                    UINT d = max(20u, ((UINT*)item->value)[i] * 10u);
                    delays.push_back(d);
                    total += d;
                }
            }
            if (delays.size() != count) { delays.clear(); total = 0; }
        }
        return true;
    }
};
static Pic saverPic, previewPic;

static void InitStars() {
    stars.clear();
    for (int i = 0; i < 180; ++i)
        stars.push_back({rand() / (float)RAND_MAX, rand() / (float)RAND_MAX, .015f + .075f * rand() / RAND_MAX});
}

static DWORD LastInput() {
    LASTINPUTINFO info = {sizeof info};
    return GetLastInputInfo(&info) ? info.dwTime : 0;
}
static DWORD IdleSeconds() { return (GetTickCount() - LastInput()) / 1000; }

static int Bounce(int room, double speed, double t) {
    return (int)(max(0, room) * fabs(fmod(t * speed + .5, 2.0) - 1));
}

// Draw one frame of a saver into a w x h surface. Used by the saver windows and the settings preview.
static void DrawSaver(HDC mem, int w, int h, const Cfg& c, Pic& pic, ULONGLONG elapsed) {
    Graphics gr(mem);
    gr.Clear(Color(255, 0, 0, 0));
    double t = elapsed / 1000.0;
    if (c.style == 1) {
        SolidBrush brush(Color(255, 75, 90, 110));
        for (const Star& s : stars) {
            int size = s.speed > .06f ? 2 : 1;
            gr.FillRectangle(&brush, (int)(w * s.x), (int)(h * fmod(s.y + s.speed * t, 1.0)), size, size);
        }
    } else if (c.style == 2) {
        wchar_t text[16];
        SYSTEMTIME now;
        GetLocalTime(&now);
        swprintf_s(text, L"%02d:%02d:%02d", now.wHour, now.wMinute, now.wSecond);
        FontFamily family(L"Segoe UI");
        Font font(&family, (REAL)max(12, min(w, h) / 12), FontStyleRegular, UnitPixel);
        SolidBrush brush(Color(255, 90, 96, 108));
        RectF box;
        gr.MeasureString(text, -1, &font, PointF(0, 0), &box);
        gr.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        gr.DrawString(text, -1, &font, PointF((REAL)Bounce((int)(w - box.Width), .04, t),
                      (REAL)Bounce((int)(h - box.Height), .06, t)), &brush);
    } else if (c.style == 3 && pic.img) {
        if (!pic.delays.empty()) {
            UINT at = (UINT)(elapsed % pic.total), frame = 0;
            while (frame + 1 < pic.delays.size() && at >= pic.delays[frame]) at -= pic.delays[frame++];
            pic.img->SelectActiveFrame(&pic.dim, frame);
        }
        double fit = c.drift ? .9 : 1.0;
        double scale = min(w * fit / pic.img->GetWidth(), h * fit / pic.img->GetHeight());
        int iw = max(1, (int)(pic.img->GetWidth() * scale)), ih = max(1, (int)(pic.img->GetHeight() * scale));
        int x = c.drift ? Bounce(w - iw, .014, t) : (w - iw) / 2;
        int y = c.drift ? Bounce(h - ih, .019, t) : (h - ih) / 2;
        float v = c.brightness / 100.f;
        ColorMatrix matrix = {v, 0, 0, 0, 0,  0, v, 0, 0, 0,  0, 0, v, 0, 0,  0, 0, 0, 1, 0,  0, 0, 0, 0, 1};
        ImageAttributes attributes;
        attributes.SetColorMatrix(&matrix);
        gr.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        gr.DrawImage(pic.img, Rect(x, y, iw, ih), 0, 0, pic.img->GetWidth(), pic.img->GetHeight(), UnitPixel, &attributes);
    }
}

static void PaintWindow(HWND hwnd, const Cfg& c, Pic& pic, ULONGLONG elapsed) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bitmap = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(mem, bitmap);
    DrawSaver(mem, rc.right, rc.bottom, c, pic, elapsed);
    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bitmap);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

static void PaintSaver(HWND hwnd) { PaintWindow(hwnd, active, saverPic, GetTickCount64() - startTime); }

static LRESULT CALLBACK SaverProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: PaintSaver(hwnd); return 0;
    case WM_TIMER: InvalidateRect(hwnd, nullptr, FALSE); return 0;
    case WM_SETCURSOR: SetCursor(nullptr); return TRUE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void StopSaver() {
    if (savers.empty()) return;
    for (HWND w : savers) DestroyWindow(w);
    savers.clear();
    saverPic.Free();
    Log("saver stopped");
    RefreshTray();
}

static bool StartSaver(bool isManual, const Cfg& c) {
    if (!savers.empty()) return false;
    active = c;
    if (active.style == 3) saverPic.Load(active.image);
    if (active.style == 3 && !saverPic.img) {
        if (isManual) MessageBoxW(hSettings, L"Choose a readable image or GIF first.", L"PixelWard", MB_ICONWARNING);
        return false;
    }
    startTime = GetTickCount64();
    UINT interval = active.style == 1 ? 40 : (active.style == 2 || (active.style == 3 && active.drift)) ? 100 : 0;
    if (!saverPic.delays.empty()) interval = 40;
    for (const Mon& m : Monitors()) {
        if (!Enabled(active, m.name)) continue;
        HWND w = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"PixelWardSaver", L"PixelWard",
                                 WS_POPUP, m.rc.left, m.rc.top, m.rc.right - m.rc.left, m.rc.bottom - m.rc.top,
                                 nullptr, nullptr, hInst, nullptr);
        if (!w) continue;
        ShowWindow(w, SW_SHOWNOACTIVATE);
        if (interval) SetTimer(w, 1, interval, nullptr);
        savers.push_back(w);
    }
    if (savers.empty()) return false;
    manual = isManual;
    baseline = LastInput();
    Log("saver started on %d monitors (%s)", (int)savers.size(), isManual ? "manual" : "idle");
    RefreshTray();
    return true;
}

static void Toggle() {
    if (!savers.empty()) StopSaver();
    else StartSaver(true, g);
}

static void Tick() {
    if (!savers.empty()) {
        DWORD input = LastInput();
        if (GetTickCount64() - startTime < 1000) baseline = input;   // ignore the input that started it
        else if (input != baseline) return StopSaver();
        if (!manual && g.media && MediaPlaying()) StopSaver();
        return;
    }
    if (IdleSeconds() >= (DWORD)g.idle && !(g.media && MediaPlaying())) StartSaver(false, g);
}

// ---------------------------------------------------------------- updates
struct Update { std::string version, sha; std::vector<BYTE> package; };
static Update update;
static bool updating;

static bool Fetch(const std::wstring& path, std::vector<BYTE>& out, size_t cap, DWORD* status) {
    HINTERNET session = WinHttpOpen(L"PixelWard", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (!session) return false;
    WinHttpSetTimeouts(session, 5000, 10000, 10000, 20000);
    HINTERNET server = WinHttpConnect(session, L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = server ? WinHttpOpenRequest(server, L"GET", path.c_str(), nullptr, nullptr, nullptr,
                                                     WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH) : nullptr;
    bool ok = false;
    DWORD size = sizeof *status;
    if (request && WinHttpSendRequest(request, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(request, nullptr) &&
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, status, &size, nullptr) &&
        *status == 200) {
        ok = true;
        BYTE chunk[16384];
        DWORD got;
        while (WinHttpReadData(request, chunk, sizeof chunk, &got) && got) {
            out.insert(out.end(), chunk, chunk + got);
            if (out.size() > cap) { ok = false; break; }
        }
    }
    if (request) WinHttpCloseHandle(request);
    if (server) WinHttpCloseHandle(server);
    WinHttpCloseHandle(session);
    return ok;
}

// result: 1 failed, 2 none published, 3 current, 4 available, 5 invalid, 6 downloaded and verified
static DWORD WINAPI CheckThread(void*) {
    std::vector<BYTE> data;
    DWORD status = 0;
    int result = 1;
    if (Fetch(std::wstring(PIXELWARD_REPO) + L"/releases/latest/download/pixelward-update.txt", data, 512, &status)) {
        std::string text(data.begin(), data.end());
        text = text.substr(0, text.find_first_of("\r\n"));
        size_t space = text.find(' ');
        int remote[3], local[3];
        std::string version = text.substr(0, space), sha = space == std::string::npos ? "" : text.substr(space + 1);
        if (space == std::string::npos || sha.size() != 64 || sha.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos ||
            !ParseVersion(version, remote) || !ParseVersion(PIXELWARD_VERSION, local)) result = 5;
        else {
            std::transform(sha.begin(), sha.end(), sha.begin(), ::tolower);
            update.version = version;
            update.sha = sha;
            result = std::lexicographical_compare(local, local + 3, remote, remote + 3) ? 4 : 3;
        }
    } else if (status == 404) result = 2;
    PostMessageW(hMain, WM_CHECKED, result, 0);
    return 0;
}
static DWORD WINAPI DownloadThread(void*) {
    std::vector<BYTE> data;
    DWORD status = 0;
    int result = 1;
    std::wstring path = std::wstring(PIXELWARD_REPO) + L"/releases/download/v" +
                        std::wstring(update.version.begin(), update.version.end()) + L"/pixelward.exe";
    if (Fetch(path, data, 32u << 20, &status))
        result = data.size() > 2 && data[0] == 'M' && data[1] == 'Z' && Sha256(data) == update.sha ? 6 : 5;
    if (result == 6) update.package = std::move(data);
    PostMessageW(hMain, WM_DOWNLOADED, result, 0);
    return 0;
}

static bool InstallUpdate() {
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!n || n >= MAX_PATH - 8) return false;
    std::wstring current = exe, fresh = current + L".new", old = current + L".old";
    HANDLE file = CreateFileW(fresh.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written;
    bool ok = WriteFile(file, update.package.data(), (DWORD)update.package.size(), &written, nullptr) &&
              written == update.package.size() && FlushFileBuffers(file);
    CloseHandle(file);
    DeleteFileW(old.c_str());
    if (ok && MoveFileExW(current.c_str(), old.c_str(), 0)) {
        if (MoveFileExW(fresh.c_str(), current.c_str(), 0)) return true;
        MoveFileExW(old.c_str(), current.c_str(), 0);   // roll back
    }
    DeleteFileW(fresh.c_str());
    return false;
}

static void CheckForUpdates() {
    if (updating) return;
    updating = true;
    update.package.clear();
    HANDLE t = CreateThread(nullptr, 0, CheckThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
    else updating = false;
}

static HWND Owner() { return hSettings && IsWindowVisible(hSettings) ? hSettings : nullptr; }

static void OnChecked(int result) {
    const wchar_t* message = nullptr;
    switch (result) {
    case 1: message = L"Could not check for updates. Check your connection and try again."; break;
    case 2: message = L"No published release was found."; break;
    case 3: message = L"PixelWard is up to date."; break;
    case 5: message = L"The update information was invalid."; break;
    case 4: {
        std::wstring ask = L"PixelWard " + std::wstring(update.version.begin(), update.version.end()) +
                           L" is available. Download and install it? PixelWard will restart.";
        if (MessageBoxW(Owner(), ask.c_str(), L"PixelWard", MB_YESNO | MB_ICONQUESTION) == IDYES) {
            HANDLE t = CreateThread(nullptr, 0, DownloadThread, nullptr, 0, nullptr);
            if (t) { CloseHandle(t); return; }
        }
        break;
    }
    }
    updating = false;
    if (message) MessageBoxW(Owner(), message, L"PixelWard", MB_ICONINFORMATION);
}

static void OnDownloaded(int result) {
    updating = false;
    if (result != 6) {
        MessageBoxW(Owner(), result == 5 ? L"The downloaded update failed verification and was discarded."
                                        : L"The update could not be downloaded.", L"PixelWard", MB_ICONWARNING);
        return;
    }
    if (!InstallUpdate()) {
        MessageBoxW(Owner(), L"The update could not be installed. Make sure the folder is writable.", L"PixelWard", MB_ICONWARNING);
        return;
    }
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    Log("updated to %s", update.version.c_str());
    ShellExecuteW(nullptr, L"open", exe, L"--tray --restarted", nullptr, SW_SHOWNORMAL);
    DestroyWindow(hMain);
}

// ---------------------------------------------------------------- tray
static NOTIFYICONDATAW nid;
static HICON iconIdle, iconActive;

static HICON MakeIcon(bool running) {
    Bitmap bitmap(32, 32, PixelFormat32bppARGB);
    {
        Graphics gr(&bitmap);
        gr.SetSmoothingMode(SmoothingModeAntiAlias);
        gr.Clear(Color(0, 0, 0, 0));
        SolidBrush dark(Color(255, 0, 0, 0));
        gr.FillEllipse(&dark, 1, 1, 30, 30);
        Pen ring(Color(255, 110, 150, 195), 3.f);
        gr.DrawEllipse(&ring, 6, 6, 20, 20);
        SolidBrush dot(Color(255, 110, 150, 195));
        gr.FillEllipse(&dot, 13, 13, 6, 6);
        if (running) {
            SolidBrush green(Color(255, 60, 200, 110));
            gr.FillEllipse(&green, 19, 19, 12, 12);
        }
    }
    HICON icon = nullptr;
    bitmap.GetHICON(&icon);
    return icon;
}

static void RefreshTray() {
    if (!nid.cbSize) return;
    nid.hIcon = savers.empty() ? iconIdle : iconActive;
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}
static void AddTray() {
    nid = {};
    nid.cbSize = sizeof nid;
    nid.hWnd = hMain;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = savers.empty() ? iconIdle : iconActive;
    swprintf_s(nid.szTip, L"PixelWard %S", PIXELWARD_VERSION);
    Shell_NotifyIconW(NIM_ADD, &nid);
}

static void SetStartup(bool on) {
    const wchar_t* key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    if (on) {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring command = std::wstring(L"\"") + exe + L"\" --tray";
        RegSetKeyValueW(HKEY_CURRENT_USER, key, L"PixelWard", REG_SZ, command.c_str(), (DWORD)((command.size() + 1) * 2));
    } else RegDeleteKeyValueW(HKEY_CURRENT_USER, key, L"PixelWard");
}

// A Start menu shortcut is what Windows Search indexes, so this makes PixelWard findable by name.
static std::wstring ShortcutPath() {
    PWSTR programs = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &programs))) return L"";
    std::wstring path = std::wstring(programs) + L"\\PixelWard.lnk";
    CoTaskMemFree(programs);
    return path;
}
static void EnsureShortcut() {
    std::wstring lnk = ShortcutPath();
    wchar_t exe[MAX_PATH];
    if (lnk.empty() || !GetModuleFileNameW(nullptr, exe, MAX_PATH)) return;
    std::wstring folder = exe;
    folder.erase(folder.find_last_of(L'\\'));
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(ShellLink), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return;
    link->SetPath(exe);
    link->SetWorkingDirectory(folder.c_str());
    link->SetIconLocation(exe, 0);
    link->SetDescription(L"OLED screen saver");
    IPersistFile* file = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file)))) {
        file->Save(lnk.c_str(), TRUE);   // rewritten every start so it follows the executable if it moves
        file->Release();
    }
    link->Release();
}

static void RegisterToggleKey(HWND hwnd, const std::wstring& text, bool warn) {
    UnregisterHotKey(hwnd, 1);
    UINT mods, vk;
    if (ParseHotkey(text, &mods, &vk) && vk && !RegisterHotKey(hwnd, 1, mods | MOD_NOREPEAT, vk) && warn)
        MessageBoxW(hSettings, L"That shortcut is already used by another program.", L"PixelWard", MB_ICONWARNING);
}

// ---------------------------------------------------------------- settings window (dark theme)
enum { ID_IDLE = 101, ID_IDLESPIN, ID_PATH, ID_BROWSE, ID_BRIGHT, ID_BRIGHTVAL, ID_DRIFT, ID_MEDIA, ID_DEBUG, ID_STARTUP,
       ID_HOTKEY, ID_RISK, ID_APPLY, ID_OPENCFG, ID_UPDATES, ID_CLOSE, ID_PREVIEW,
       ID_STYLE0 = 120, ID_MONITOR = 200, ID_HEAD = 300, ID_GRAY, ID_TEXT };
static const COLORREF BG = RGB(30, 31, 34), PANEL = RGB(43, 45, 49), TEXTC = RGB(226, 228, 231), GRAYC = RGB(137, 141, 148),
                      BLUE = RGB(79, 142, 247), ACCENT = RGB(47, 107, 235), BUTTON = RGB(52, 54, 59), EDGE = RGB(78, 80, 86);
static const COLORREF GOOD = RGB(76, 200, 120), WARN = RGB(240, 180, 60), BAD = RGB(235, 90, 90);
static HBRUSH bgBrush, editBrush;
static int dpi = 96;
static HFONT uiFont, boldFont;
static COLORREF riskColor = GOOD;
static bool checks[512];
static int curStyle;
static std::vector<HWND> headings;
static ULONGLONG previewStart;
static int S(int v) { return MulDiv(v, dpi, 96); }
static Color Col(COLORREF c) { return Color(255, GetRValue(c), GetGValue(c), GetBValue(c)); }

static std::wstring Text(int id) {
    wchar_t buffer[2048];
    GetDlgItemTextW(hSettings, id, buffer, 2048);
    return buffer;
}
static bool Ready() { return hSettings && GetDlgItem(hSettings, ID_HOTKEY); }
static bool Checked(int id) { return checks[id]; }
static void SetCheck(int id, bool on) {
    checks[id] = on;
    if (hSettings) InvalidateRect(GetDlgItem(hSettings, id), nullptr, FALSE);
}
static int Brightness() { return (int)SendDlgItemMessageW(hSettings, ID_BRIGHT, TBM_GETPOS, 0, 0); }

// Read the controls without validating them (also drives the live preview).
static Cfg ControlsCfg() {
    Cfg c = g;
    if (!Ready()) return c;
    BOOL ok;
    c.idle = GetDlgItemInt(hSettings, ID_IDLE, &ok, FALSE);
    c.brightness = Brightness();
    c.style = curStyle;
    c.image = Text(ID_PATH);
    c.drift = Checked(ID_DRIFT);
    c.media = Checked(ID_MEDIA);
    c.debug = Checked(ID_DEBUG);
    c.startup = Checked(ID_STARTUP);
    c.hotkey = Text(ID_HOTKEY);
    c.off.clear();
    std::vector<Mon> monitors = Monitors();
    for (size_t i = 0; i < monitors.size(); ++i)
        if (!Checked(ID_MONITOR + (int)i)) c.off.push_back(monitors[i].name);
    return c;
}

// Returns false after explaining what is invalid.
static bool ReadControls(Cfg& c, bool report) {
    auto fail = [&](const wchar_t* why) { if (report) MessageBoxW(hSettings, why, L"PixelWard", MB_ICONWARNING); return false; };
    c = ControlsCfg();
    if (c.idle < 5 || c.idle > 86400) return fail(L"Idle timeout must be between 5 and 86400 seconds.");
    UINT mods, vk;
    if (!ParseHotkey(c.hotkey, &mods, &vk))
        return fail(L"Use a shortcut such as Ctrl+Alt+O (modifier plus letter, digit or F1-F24), or leave it empty.");
    if (c.style == 3) {
        Image test(c.image.c_str());
        if (test.GetLastStatus() != Ok) return fail(L"Select a readable image or GIF.");
    }
    return true;
}

static void UpdateRisk() {
    if (!Ready()) return;
    std::wstring text;
    riskColor = GOOD;
    if (curStyle != 3) text = L"Burn-in risk: none. Built-in styles are dim and always moving.";
    else {
        Image image(Text(ID_PATH).c_str());
        if (image.GetLastStatus() != Ok) {
            text = L"Choose a readable image or GIF to estimate burn-in risk.";
            riskColor = GRAYC;
        } else {
            std::vector<RECT> screens;
            std::vector<Mon> monitors = Monitors();
            for (size_t i = 0; i < monitors.size(); ++i)
                if (Checked(ID_MONITOR + (int)i)) screens.push_back(monitors[i].rc);
            text = Estimate(image, Brightness(), Checked(ID_DRIFT), screens);
            riskColor = text.find(L"Moderate") != std::wstring::npos ? WARN : text.find(L"High") != std::wstring::npos ? BAD : GOOD;
        }
    }
    SetDlgItemTextW(hSettings, ID_RISK, text.c_str());
    InvalidateRect(GetDlgItem(hSettings, ID_RISK), nullptr, TRUE);
}

static void FillControls() {
    SetDlgItemInt(hSettings, ID_IDLE, g.idle, FALSE);
    SendDlgItemMessageW(hSettings, ID_BRIGHT, TBM_SETPOS, TRUE, g.brightness);
    SetDlgItemTextW(hSettings, ID_BRIGHTVAL, (std::to_wstring(g.brightness) + L"%").c_str());
    SetDlgItemTextW(hSettings, ID_PATH, g.image.c_str());
    SetDlgItemTextW(hSettings, ID_HOTKEY, g.hotkey.c_str());
    curStyle = g.style;
    for (int i = 0; i < 4; ++i) InvalidateRect(GetDlgItem(hSettings, ID_STYLE0 + i), nullptr, FALSE);
    SetCheck(ID_DRIFT, g.drift);
    SetCheck(ID_MEDIA, g.media);
    SetCheck(ID_DEBUG, g.debug);
    SetCheck(ID_STARTUP, g.startup);
    std::vector<Mon> monitors = Monitors();
    for (size_t i = 0; i < monitors.size(); ++i) SetCheck(ID_MONITOR + (int)i, Enabled(g, monitors[i].name));
    UpdateRisk();
}

static void ApplySettings() {
    Cfg c;
    if (!ReadControls(c, true)) return;
    g = c;
    debugLog = g.debug;
    if (!SaveConfig(g)) MessageBoxW(hSettings, L"Could not save settings.", L"PixelWard", MB_ICONWARNING);
    SetStartup(g.startup);
    RegisterToggleKey(hMain, g.hotkey, true);
}

static void RoundFill(Graphics& gr, RectF r, REAL radius, Color color) {
    GraphicsPath path;
    REAL d = radius * 2;
    path.AddArc(r.X, r.Y, d, d, 180, 90);
    path.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    path.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    path.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    path.CloseFigure();
    SolidBrush brush(color);
    gr.FillPath(&brush, &path);
}

static void DrawButton(const DRAWITEMSTRUCT* d) {
    int id = (int)d->CtlID;
    bool pressed = d->itemState & ODS_SELECTED, focus = d->itemState & ODS_FOCUS;
    bool check = id == ID_DRIFT || id == ID_MEDIA || id == ID_DEBUG || id == ID_STARTUP || (id >= ID_MONITOR && id < ID_HEAD);
    bool style = id >= ID_STYLE0 && id < ID_STYLE0 + 4;
    HDC dc = d->hDC;
    RECT rc = d->rcItem;
    FillRect(dc, &rc, bgBrush);
    wchar_t text[256];
    GetWindowTextW(d->hwndItem, text, 256);
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, uiFont);
    Graphics gr(dc);
    gr.SetSmoothingMode(SmoothingModeAntiAlias);
    if (check) {
        REAL box = (REAL)S(18), top = (rc.bottom - rc.top - box) / 2;
        RectF r(1, top, box, box);
        if (checks[id]) RoundFill(gr, r, (REAL)S(4), Col(ACCENT));
        else {
            RoundFill(gr, r, (REAL)S(4), Col(EDGE));
            RoundFill(gr, RectF(r.X + 1, r.Y + 1, r.Width - 2, r.Height - 2), (REAL)S(4), Col(PANEL));
        }
        if (checks[id]) {
            Pen pen(Color(255, 255, 255, 255), (REAL)max(2, S(2)));
            pen.SetLineJoin(LineJoinRound);
            pen.SetStartCap(LineCapRound);
            pen.SetEndCap(LineCapRound);
            PointF points[3] = {PointF(r.X + box * .25f, r.Y + box * .52f), PointF(r.X + box * .43f, r.Y + box * .70f),
                                PointF(r.X + box * .76f, r.Y + box * .30f)};
            gr.DrawLines(&pen, points, 3);
        }
        RECT t = rc;
        t.left += (LONG)box + S(10);
        SetTextColor(dc, TEXTC);
        DrawTextW(dc, text, -1, &t, DT_VCENTER | DT_SINGLELINE | DT_LEFT);
        if (focus) DrawFocusRect(dc, &t);
    } else {
        COLORREF fill = style ? (curStyle == id - ID_STYLE0 ? ACCENT : BUTTON) : (id == ID_APPLY ? ACCENT : BUTTON);
        if (pressed) fill = RGB(GetRValue(fill) * 3 / 4, GetGValue(fill) * 3 / 4, GetBValue(fill) * 3 / 4);
        RoundFill(gr, RectF(.5f, .5f, (REAL)(rc.right - rc.left - 1), (REAL)(rc.bottom - rc.top - 1)), (REAL)S(5), Col(fill));
        SetTextColor(dc, RGB(255, 255, 255));
        DrawTextW(dc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (focus) {
            RECT f = rc;
            InflateRect(&f, -S(3), -S(3));
            DrawFocusRect(dc, &f);
        }
    }
}

static LRESULT CALLBACK PreviewProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: SetTimer(hwnd, 1, 50, nullptr); return 0;
    case WM_TIMER: InvalidateRect(hwnd, nullptr, FALSE); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        Cfg c = ControlsCfg();
        if (c.style == 3 && previewPic.path != c.image) previewPic.Load(c.image);
        PaintWindow(hwnd, c, previewPic, GetTickCount64() - previewStart);
        return 0;
    }
    case WM_DESTROY: previewPic.Free(); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static LRESULT CALLBACK SettingsProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        hSettings = hwnd;
        previewStart = GetTickCount64();
        BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                     GetSystemMetricsForDpi(SM_CXICON, dpi), GetSystemMetricsForDpi(SM_CYICON, dpi), LR_DEFAULTCOLOR));
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                     GetSystemMetricsForDpi(SM_CXSMICON, dpi), GetSystemMetricsForDpi(SM_CYSMICON, dpi), LR_DEFAULTCOLOR));
        headings.clear();
        auto child = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, DWORD ex = 0) {
            return CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), hwnd,
                                   (HMENU)(INT_PTR)id, hInst, nullptr);
        };
        auto label = [&](const wchar_t* text, int x, int y, int w, int h = 20, int id = ID_TEXT) {
            return child(L"STATIC", text, SS_LEFT, x, y, w, h, id);
        };
        auto heading = [&](const wchar_t* text, int x, int y) { headings.push_back(label(text, x, y, 200, 20, ID_HEAD)); };
        auto edit = [&](int x, int y, int w, int id, DWORD style = 0) {
            HWND e = child(L"EDIT", L"", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL | style, x, y, w, 26, id);
            SetWindowTheme(e, L"DarkMode_CFD", nullptr);
            return e;
        };
        auto push = [&](const wchar_t* text, int x, int y, int w, int h, int id) {
            child(L"BUTTON", text, WS_TABSTOP | BS_OWNERDRAW, x, y, w, h, id);
        };
        auto checkbox = [&](const wchar_t* text, int x, int y, int w, int id) {
            child(L"BUTTON", text, WS_TABSTOP | BS_OWNERDRAW, x, y, w, 24, id);
        };

        // Left column
        heading(L"TIMING", 24, 20);
        label(L"Idle timeout (seconds):", 24, 52, 170);
        HWND idle = edit(200, 48, 100, ID_IDLE, ES_NUMBER);
        HWND spin = child(UPDOWN_CLASSW, nullptr, UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS | UDS_NOTHOUSANDS,
                          0, 0, 0, 0, ID_IDLESPIN);
        SendMessageW(spin, UDM_SETBUDDY, (WPARAM)idle, 0);
        SendMessageW(spin, UDM_SETRANGE32, 5, 86400);
        SetWindowTheme(spin, L"DarkMode_Explorer", nullptr);
        heading(L"BEHAVIOR", 24, 96);
        checkbox(L"Stay off while audio is playing", 24, 124, 330, ID_MEDIA);
        checkbox(L"Debug mode", 24, 154, 330, ID_DEBUG);
        checkbox(L"Start PixelWard with Windows", 24, 184, 330, ID_STARTUP);
        heading(L"MONITORS", 24, 228);
        std::vector<Mon> monitors = Monitors();
        int y = 256;
        for (size_t i = 0; i < monitors.size(); ++i, y += 30) checkbox(monitors[i].label.c_str(), 24, y, 330, ID_MONITOR + (int)i);
        int bottom = max(548, y + 20);

        // Right column
        heading(L"SCREEN SAVER", 384, 20);
        for (int i = 0; i < 4; ++i) push(STYLES[i], 384 + i * 80, 46, 74, 34, ID_STYLE0 + i);
        label(L"Image / GIF:", 384, 98, 90);
        edit(476, 94, 138, ID_PATH);
        push(L"Browse...", 620, 94, 76, 26, ID_BROWSE);
        label(L"Brightness:", 384, 134, 90);
        HWND slider = child(TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 474, 130, 170, 28, ID_BRIGHT);
        SendMessageW(slider, TBM_SETRANGE, TRUE, MAKELONG(1, 100));
        SetWindowTheme(slider, L"DarkMode_Explorer", nullptr);
        label(L"100%", 650, 134, 46, 20, ID_BRIGHTVAL);
        checkbox(L"Slowly drift the image (burn-in protection)", 384, 170, 312, ID_DRIFT);
        label(L"Toggle hotkey:", 384, 208, 100);
        edit(490, 204, 100, ID_HOTKEY);
        label(L"e.g. Ctrl+Alt+O", 598, 208, 100, 20, ID_GRAY);
        heading(L"LIVE PREVIEW", 384, 246);
        child(L"PixelWardPreview", L"", 0, 384, 272, 312, 176, ID_PREVIEW);
        label(L"", 384, 456, 312, 38, ID_RISK);
        label(L"Use at your own risk: burn-in scores are estimates, not guarantees. The authors accept no responsibility "
              L"for panel damage.", 384, 500, 312, 44, ID_GRAY);

        // Bottom row
        push(L"Apply", 24, bottom, 110, 36, ID_APPLY);
        push(L"Open config file", 142, bottom, 130, 36, ID_OPENCFG);
        push(L"Close", 280, bottom, 74, 36, ID_CLOSE);
        push(L"Check for updates", 546, bottom, 150, 36, ID_UPDATES);

        EnumChildWindows(hwnd, [](HWND c, LPARAM) -> BOOL { SendMessageW(c, WM_SETFONT, (WPARAM)uiFont, TRUE); return TRUE; }, 0);
        for (HWND h : headings) SendMessageW(h, WM_SETFONT, (WPARAM)boldFont, TRUE);
        RECT rc = {0, 0, S(720), S(bottom + 60)};
        AdjustWindowRectExForDpi(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, 0, dpi);
        SetWindowPos(hwnd, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        FillControls();
        return 0;
    }
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wp, TEXTC);
        SetBkColor((HDC)wp, PANEL);
        return (LRESULT)editBrush;
    case WM_CTLCOLORSTATIC: {
        int id = GetDlgCtrlID((HWND)lp);
        SetBkColor((HDC)wp, BG);
        SetTextColor((HDC)wp, id == ID_HEAD ? BLUE : id == ID_GRAY ? GRAYC : id == ID_RISK ? riskColor : TEXTC);
        return (LRESULT)bgBrush;
    }
    case WM_DRAWITEM: DrawButton((const DRAWITEMSTRUCT*)lp); return TRUE;
    case WM_HSCROLL:
        if ((HWND)lp == GetDlgItem(hwnd, ID_BRIGHT)) {
            SetDlgItemTextW(hwnd, ID_BRIGHTVAL, (std::to_wstring(Brightness()) + L"%").c_str());
            SetTimer(hwnd, 1, 200, nullptr);
        }
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        bool check = id == ID_DRIFT || id == ID_MEDIA || id == ID_DEBUG || id == ID_STARTUP || (id >= ID_MONITOR && id < ID_HEAD);
        if (id == ID_PATH && code == EN_CHANGE) SetTimer(hwnd, 1, 400, nullptr);
        else if (id >= ID_STYLE0 && id < ID_STYLE0 + 4 && code == BN_CLICKED) {
            curStyle = id - ID_STYLE0;
            for (int i = 0; i < 4; ++i) InvalidateRect(GetDlgItem(hwnd, ID_STYLE0 + i), nullptr, FALSE);
            UpdateRisk();
        } else if (check && code == BN_CLICKED) {
            SetCheck(id, !checks[id]);
            if (id == ID_DRIFT || id >= ID_MONITOR) UpdateRisk();
        } else if (id == ID_BROWSE && code == BN_CLICKED) {
            wchar_t file[MAX_PATH] = L"";
            OPENFILENAMEW ofn = {sizeof ofn};
            ofn.hwndOwner = hwnd;
            ofn.lpstrFilter = L"Images\0*.png;*.jpg;*.jpeg;*.gif;*.bmp\0All files\0*.*\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = MAX_PATH;
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (GetOpenFileNameW(&ofn)) {
                SetDlgItemTextW(hwnd, ID_PATH, file);
                curStyle = 3;
                for (int i = 0; i < 4; ++i) InvalidateRect(GetDlgItem(hwnd, ID_STYLE0 + i), nullptr, FALSE);
                UpdateRisk();
            }
        } else if (id == ID_APPLY && code == BN_CLICKED) ApplySettings();
        else if (id == ID_OPENCFG && code == BN_CLICKED) {
            SaveConfig(g);
            ShellExecuteW(hwnd, L"open", IniPath().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (id == ID_UPDATES && code == BN_CLICKED) CheckForUpdates();
        else if (id == ID_CLOSE && code == BN_CLICKED) ShowWindow(hwnd, SW_HIDE);
        return 0;
    }
    case WM_TIMER: KillTimer(hwnd, 1); UpdateRisk(); return 0;
    case WM_CLOSE: ShowWindow(hwnd, SW_HIDE); return 0;
    case WM_DESTROY: hSettings = nullptr; return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void ShowSettings() {
    StopSaver();
    if (!hSettings) {
        CreateWindowExW(0, L"PixelWardSettings", L"PixelWard Settings",
                        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                        CW_USEDEFAULT, CW_USEDEFAULT, S(720), S(620), nullptr, nullptr, hInst, nullptr);
    } else FillControls();
    ShowWindow(hSettings, SW_SHOWNORMAL);
    SetForegroundWindow(hSettings);
}

// ---------------------------------------------------------------- main window and tray menu
enum { CMD_TOGGLE = 1, CMD_STYLE = 10, CMD_SETTINGS = 20, CMD_STARTUP, CMD_UPDATES, CMD_EXIT };

static void TrayMenu() {
    HMENU menu = CreatePopupMenu(), styles = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, CMD_TOGGLE, savers.empty() ? L"Start screen saver" : L"Stop screen saver");
    for (int i = 0; i < 4; ++i) AppendMenuW(styles, MF_STRING | (g.style == i ? MF_CHECKED : 0), CMD_STYLE + i, STYLES[i]);
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)styles, L"Screen saver style");
    AppendMenuW(menu, MF_STRING, CMD_SETTINGS, L"Settings...");
    AppendMenuW(menu, MF_STRING | (g.startup ? MF_CHECKED : 0), CMD_STARTUP, L"Start with Windows");
    AppendMenuW(menu, MF_STRING, CMD_UPDATES, L"Check for updates");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_EXIT, L"Exit");
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(hMain);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hMain, nullptr);
    PostMessageW(hMain, WM_NULL, 0, 0);
    DestroyMenu(menu);   // also destroys the submenu
    if (cmd == CMD_TOGGLE) Toggle();
    else if (cmd >= CMD_STYLE && cmd < CMD_STYLE + 4) {
        int style = cmd - CMD_STYLE;
        if (style == 3 && Image(g.image.c_str()).GetLastStatus() != Ok) ShowSettings();   // choose an image first
        else { g.style = style; SaveConfig(g); }
    } else if (cmd == CMD_SETTINGS) ShowSettings();
    else if (cmd == CMD_STARTUP) { g.startup = !g.startup; SetStartup(g.startup); SaveConfig(g); }
    else if (cmd == CMD_UPDATES) CheckForUpdates();
    else if (cmd == CMD_EXIT) DestroyWindow(hMain);
}

static LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    static UINT taskbarCreated;
    switch (msg) {
    case WM_CREATE:
        taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        SetTimer(hwnd, 1, 250, nullptr);
        return 0;
    case WM_TIMER: Tick(); return 0;
    case WM_HOTKEY: Toggle(); return 0;
    case WM_TRAY:
        if (lp == WM_LBUTTONUP) Toggle();
        else if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) TrayMenu();
        return 0;
    case WM_SHOW: ShowSettings(); return 0;
    case WM_TOGGLE: Toggle(); return 0;
    case WM_CHECKED: OnChecked((int)wp); return 0;
    case WM_DOWNLOADED: OnDownloaded((int)wp); return 0;
    case WM_DISPLAYCHANGE:
        StopSaver();
        if (hSettings) DestroyWindow(hSettings);
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMSUSPEND || wp == PBT_APMRESUMEAUTOMATIC) StopSaver();   // never show a stale saver after sleep
        return TRUE;
    case WM_DESTROY:
        StopSaver();
        Shell_NotifyIconW(NIM_DELETE, &nid);
        PostQuitMessage(0);
        return 0;
    default:
        if (taskbarCreated && msg == taskbarCreated) AddTray();
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- self test
static int SelfTest(const wchar_t* report) {
    std::string out;
    int failures = 0;
    auto check = [&](bool ok, const char* what) { out += std::string(ok ? "ok   " : "FAIL ") + what + "\n"; failures += !ok; };
    check(Sha256({'a', 'b', 'c'}) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "sha256 test vector");
    UINT mods, vk;
    check(ParseHotkey(L"Ctrl+Alt+O", &mods, &vk) && mods == (MOD_CONTROL | MOD_ALT) && vk == 'O', "hotkey parse");
    check(ParseHotkey(L"ctrl+shift+f9", &mods, &vk) && vk == VK_F9, "hotkey function key");
    check(!ParseHotkey(L"O", &mods, &vk) && !ParseHotkey(L"Ctrl+Foo", &mods, &vk) && !ParseHotkey(L"Ctrl+F25", &mods, &vk),
          "hotkey rejects bad input");
    check(ParseHotkey(L"", &mods, &vk) && !vk, "empty hotkey disables");
    int a[3], b[3];
    check(ParseVersion("1.2.10", a) && ParseVersion("1.10.0", b) && std::lexicographical_compare(a, a + 3, b, b + 3), "version order");
    Cfg c;
    c.idle = 77; c.style = 2; c.brightness = 33; c.drift = false; c.image = L"C:\\x ; y\\\x661f.png"; c.hotkey = L"Ctrl+Shift+F9";
    std::vector<Mon> monitors = Monitors();
    check(!monitors.empty(), "monitors found");
    if (!monitors.empty()) c.off.push_back(monitors[0].name);
    check(SaveConfig(c), "config saves");
    Cfg loaded;
    LoadConfig(loaded);
    check(loaded.idle == 77 && loaded.style == 2 && loaded.brightness == 33 && !loaded.drift && loaded.image == c.image &&
          loaded.hotkey == c.hotkey && loaded.off == c.off, "config round trip");
    for (int white = 1; white >= 0; --white) {
        Bitmap bitmap(50, 50, PixelFormat32bppARGB);
        { Graphics gr(&bitmap); gr.Clear(white ? Color(255, 255, 255, 255) : Color(255, 0, 0, 0)); }
        std::wstring text = Estimate(bitmap, 100, false, {});
        check(text.find(white ? L"High" : L"Low") != std::wstring::npos, white ? "white image scores High" : "black image scores Low");
    }
    g = c;
    g.off.clear();
    g.style = 1;
    check(StartSaver(true, g) && savers.size() == monitors.size(), "saver covers every monitor");
    MSG msg;
    for (ULONGLONG end = GetTickCount64() + 400; GetTickCount64() < end;) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        Sleep(10);
    }
    bool visible = !savers.empty();
    for (HWND w : savers) visible = visible && IsWindowVisible(w);
    check(visible, "saver windows visible");
    StopSaver();
    check(savers.empty(), "saver stops");
    FILE* f = _wfopen(report, L"wb");
    if (f) { fwrite(out.data(), 1, out.size(), f); fclose(f); }
    return failures;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    hInst = instance;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int argc;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool tray = false, toggle = false, selftest = false, uninstall = false;
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        tray |= a == L"--tray";
        toggle |= a == L"--toggle";
        debugLog |= a == L"--debug";
        selftest |= a == L"--selftest";
        uninstall |= a == L"--uninstall";
    }
    if (uninstall) {   // remove the Start menu shortcut and the start-with-Windows entry
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        std::wstring lnk = ShortcutPath();
        if (!lnk.empty()) DeleteFileW(lnk.c_str());
        SetStartup(false);
        return 0;
    }
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\PixelWard.Single");
    if (!selftest && GetLastError() == ERROR_ALREADY_EXISTS) {
        for (int tries = 0; tries < 20; ++tries) {
            if (HWND other = FindWindowW(L"PixelWardMain", nullptr)) {
                PostMessageW(other, toggle ? WM_TOGGLE : WM_SHOW, 0, 0);
                return 0;
            }
            Sleep(100);
        }
        return 1;
    }
    GdiplusStartupInput startup;
    ULONG_PTR token;
    GdiplusStartup(&token, &startup, nullptr);
    INITCOMMONCONTROLSEX controls = {sizeof controls, ICC_BAR_CLASSES | ICC_UPDOWN_CLASS};
    InitCommonControlsEx(&controls);
    bgBrush = CreateSolidBrush(BG);
    editBrush = CreateSolidBrush(PANEL);
    InitStars();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    // Remove the executable left behind by a previous self-update.
    wchar_t exe[MAX_PATH];
    if (GetModuleFileNameW(nullptr, exe, MAX_PATH) < MAX_PATH - 8) DeleteFileW((std::wstring(exe) + L".old").c_str());
    LoadConfig(g);
    debugLog |= g.debug;
    if (!selftest && !GetEnvironmentVariableW(L"PIXELWARD_HOME", nullptr, 0)) EnsureShortcut();
    Log("PixelWard %s started", PIXELWARD_VERSION);

    WNDCLASSW cls = {};
    cls.hInstance = instance;
    cls.lpszClassName = L"PixelWardMain";
    cls.lpfnWndProc = MainProc;
    RegisterClassW(&cls);
    cls.lpszClassName = L"PixelWardSaver";
    cls.lpfnWndProc = SaverProc;
    cls.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RegisterClassW(&cls);
    cls.lpszClassName = L"PixelWardSettings";
    cls.lpfnWndProc = SettingsProc;
    cls.hbrBackground = bgBrush;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&cls);
    cls.lpszClassName = L"PixelWardPreview";
    cls.lpfnWndProc = PreviewProc;
    cls.hbrBackground = nullptr;
    RegisterClassW(&cls);

    dpi = GetDpiForSystem();
    NONCLIENTMETRICSW metrics = {sizeof metrics};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0, dpi);
    uiFont = CreateFontIndirectW(&metrics.lfMessageFont);
    LOGFONTW bold = metrics.lfMessageFont;
    bold.lfWeight = FW_BOLD;
    boldFont = CreateFontIndirectW(&bold);
    iconIdle = MakeIcon(false);
    iconActive = MakeIcon(true);

    hMain = CreateWindowExW(0, L"PixelWardMain", L"PixelWard", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    int code = 0;
    if (selftest) {
        code = argc > 2 ? SelfTest(argv[argc - 1]) : 1;
    } else {
        AddTray();
        RegisterToggleKey(hMain, g.hotkey, false);
        if (g.startup) SetStartup(true);
        if (!tray) ShowSettings();
        if (toggle) Toggle();
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (hSettings && IsDialogMessageW(hSettings, &msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    DestroyIcon(iconIdle);
    DestroyIcon(iconActive);
    GdiplusShutdown(token);
    CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return code;
}
