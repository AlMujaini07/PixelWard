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
#include <map>
#include <string>
#include <vector>
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <audiopolicy.h>
#include <wtsapi32.h>
#include <oleacc.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <powrprof.h>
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
#pragma comment(lib, "wtsapi32.lib")
#pragma comment(lib, "oleacc.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "powrprof.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

using namespace Gdiplus;

enum { WM_TRAY = WM_APP + 1, WM_SHOW = WM_APP + 2, WM_TOGGLE = WM_APP + 3,
       WM_CHECKED = WM_APP + 4, WM_DOWNLOADED = WM_APP + 5 };
static const wchar_t* STYLES[] = {L"Black", L"Starfield", L"Clock", L"Custom"};

// ---------------------------------------------------------------- configuration
struct Cfg {
    int idle = 300, style = 0, brightness = 50, driftSpeed = 30, starCount = 180, starSpeed = 50, clockSize = 100, fade = 0, edge = 0, clockColor = 0, clockSpeed = 30;
    bool perMonitor = false, perMonitorMedia = false, skipFullscreen = true, autoUpdate = true;
    bool drift = true, media = true, startup = false, debug = false, fill = false, clock24 = true, clockSeconds = true, wake = true, clockDate = false, clockMove = true;
    std::wstring image, hotkey = L"Ctrl+Alt+O", clockFont = L"Segoe UI";
    std::vector<std::wstring> off;   // device names of monitors without the saver
    bool operator==(const Cfg& o) const {
        return idle == o.idle && style == o.style && brightness == o.brightness && driftSpeed == o.driftSpeed &&
               drift == o.drift && media == o.media && startup == o.startup && debug == o.debug &&
               starCount == o.starCount && starSpeed == o.starSpeed && clockSize == o.clockSize && fade == o.fade && edge == o.edge &&
               clockColor == o.clockColor && clockSpeed == o.clockSpeed && clockDate == o.clockDate &&
               clockMove == o.clockMove && clockFont == o.clockFont && fill == o.fill && clock24 == o.clock24 && clockSeconds == o.clockSeconds && wake == o.wake &&
               image == o.image && hotkey == o.hotkey && off == o.off &&
               perMonitor == o.perMonitor && perMonitorMedia == o.perMonitorMedia && skipFullscreen == o.skipFullscreen && autoUpdate == o.autoUpdate;
    }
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
    c.driftSpeed = std::clamp((int)GetPrivateProfileIntW(L"saver", L"driftSpeed", 30, ini.c_str()), 1, 100);
    c.starCount = std::clamp((int)GetPrivateProfileIntW(L"saver", L"starCount", 180, ini.c_str()), 20, 600);
    c.starSpeed = std::clamp((int)GetPrivateProfileIntW(L"saver", L"starSpeed", 50, ini.c_str()), 10, 200);
    c.clockSize = std::clamp((int)GetPrivateProfileIntW(L"saver", L"clockSize", 100, ini.c_str()), 40, 250);
    c.fade = std::clamp((int)GetPrivateProfileIntW(L"saver", L"fadeSeconds", 0, ini.c_str()), 0, 10);
    c.edge = std::clamp((int)GetPrivateProfileIntW(L"saver", L"edgePixels", 0, ini.c_str()), 0, 32);
    c.fill = GetPrivateProfileIntW(L"saver", L"fill", 0, ini.c_str()) != 0;
    c.clock24 = GetPrivateProfileIntW(L"saver", L"clock24", 1, ini.c_str()) != 0;
    c.clockSeconds = GetPrivateProfileIntW(L"saver", L"clockSeconds", 1, ini.c_str()) != 0;
    c.wake = GetPrivateProfileIntW(L"saver", L"respectWake", 1, ini.c_str()) != 0;
    c.clockColor = std::clamp((int)GetPrivateProfileIntW(L"saver", L"clockColor", 0, ini.c_str()), 0, 6);
    c.clockSpeed = std::clamp((int)GetPrivateProfileIntW(L"saver", L"clockSpeed", 30, ini.c_str()), 1, 100);
    c.clockDate = GetPrivateProfileIntW(L"saver", L"clockDate", 0, ini.c_str()) != 0;
    c.clockMove = GetPrivateProfileIntW(L"saver", L"clockMove", 1, ini.c_str()) != 0;
    c.clockFont = ReadString(L"saver", L"clockFont", L"Segoe UI");
    c.perMonitor = GetPrivateProfileIntW(L"saver", L"perMonitorIdle", 0, ini.c_str()) != 0;
    c.perMonitorMedia = GetPrivateProfileIntW(L"saver", L"perMonitorAudio", 0, ini.c_str()) != 0;
    c.skipFullscreen = GetPrivateProfileIntW(L"saver", L"skipFullscreen", 1, ini.c_str()) != 0;
    c.autoUpdate = GetPrivateProfileIntW(L"saver", L"autoUpdateCheck", 1, ini.c_str()) != 0;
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
              number(L"saver", L"brightness", c.brightness) && number(L"saver", L"driftSpeed", c.driftSpeed) && number(L"saver", L"starCount", c.starCount) &&
              number(L"saver", L"starSpeed", c.starSpeed) && number(L"saver", L"clockSize", c.clockSize) &&
              number(L"saver", L"fadeSeconds", c.fade) && number(L"saver", L"edgePixels", c.edge) &&
              number(L"saver", L"fill", c.fill) && number(L"saver", L"clock24", c.clock24) &&
              number(L"saver", L"clockSeconds", c.clockSeconds) && number(L"saver", L"respectWake", c.wake) && number(L"saver", L"clockColor", c.clockColor) &&
              number(L"saver", L"clockSpeed", c.clockSpeed) && number(L"saver", L"clockDate", c.clockDate) &&
              number(L"saver", L"clockMove", c.clockMove) &&
              WritePrivateProfileStringW(L"saver", L"clockFont", c.clockFont.c_str(), ini.c_str()) && number(L"saver", L"drift", c.drift) &&
              number(L"saver", L"media", c.media) && number(L"saver", L"startup", c.startup) && number(L"saver", L"debug", c.debug) &&
              WritePrivateProfileStringW(L"saver", L"image", c.image.c_str(), ini.c_str()) &&
              WritePrivateProfileStringW(L"saver", L"hotkey", c.hotkey.c_str(), ini.c_str()) &&
              number(L"saver", L"perMonitorIdle", c.perMonitor) && number(L"saver", L"perMonitorAudio", c.perMonitorMedia) &&
              number(L"saver", L"skipFullscreen", c.skipFullscreen) && number(L"saver", L"autoUpdateCheck", c.autoUpdate);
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

// Strict "major.minor.patch": digits only, no leading zeros, each part at most 65535.
static bool ParseVersion(const std::string& text, int out[3]) {
    size_t i = 0;
    for (int part = 0; part < 3; ++part) {
        size_t start = i;
        long v = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
            v = v * 10 + (text[i++] - '0');
            if (v > 65535) return false;
        }
        if (i == start || (text[start] == '0' && i - start > 1)) return false;
        out[part] = (int)v;
        if (part < 2 && (i >= text.size() || text[i++] != '.')) return false;
    }
    return i == text.size();
}

// Manifest line: "<version> <64 hex sha256>". result: 3 current, 4 available, 5 invalid.
static int ParseManifest(std::string text, const char* localVersion, std::string* versionOut, std::string* shaOut) {
    text = text.substr(0, text.find_first_of("\r\n"));
    size_t space = text.find(' ');
    if (space == std::string::npos) return 5;
    std::string version = text.substr(0, space), sha = text.substr(space + 1);
    int remote[3], local[3];
    if (sha.size() != 64 || sha.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos ||
        !ParseVersion(version, remote) || !ParseVersion(localVersion, local)) return 5;
    std::transform(sha.begin(), sha.end(), sha.begin(), ::tolower);
    *versionOut = version;
    *shaOut = sha;
    return std::lexicographical_compare(local, local + 3, remote, remote + 3) ? 4 : 3;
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

// ---------------------------------------------------------------- media, fullscreen and session detection
struct MediaInfo { bool playing = false, unattributed = false; std::vector<std::wstring> devices; };
static bool Contains(const std::vector<std::wstring>& list, const std::wstring& item) {
    return std::find(list.begin(), list.end(), item) != list.end();
}
static std::wstring MonitorDeviceOf(HWND w) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof info;
    return GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &info) ? info.szDevice : L"?";
}
static std::wstring MonitorDeviceAt(POINT p) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof info;
    return GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &info) ? info.szDevice : L"?";
}
static std::wstring ProcessPath(DWORD pid) {
    std::wstring path;
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t buffer[MAX_PATH * 2];
        DWORD n = (DWORD)std::size(buffer);
        if (QueryFullProcessImageNameW(p, 0, buffer, &n)) path.assign(buffer, n);
        CloseHandle(p);
    }
    return path;
}
// Monitors that show a visible window of the given program. Browsers play audio from a helper process,
// so matching on the executable finds the browser windows.
static std::vector<std::wstring> MonitorsOfProgram(const std::wstring& exe) {
    struct Ctx { const std::wstring* exe; std::map<DWORD, std::wstring> paths; std::vector<std::wstring> out; } ctx{&exe, {}, {}};
    EnumWindows([](HWND w, LPARAM p) -> BOOL {
        Ctx* c = (Ctx*)p;
        if (!IsWindowVisible(w) || IsIconic(w) || GetWindow(w, GW_OWNER)) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        auto it = c->paths.find(pid);
        if (it == c->paths.end()) it = c->paths.emplace(pid, ProcessPath(pid)).first;
        if (it->second != *c->exe) return TRUE;
        std::wstring device = MonitorDeviceOf(w);
        if (!Contains(c->out, device)) c->out.push_back(device);
        return TRUE;
    }, (LPARAM)&ctx);
    return ctx.out;
}

// Is audio audible, and which monitors show the programs playing it? Cached for a second.
static MediaInfo Media() {
    static ULONGLONG checked;
    static MediaInfo last;
    ULONGLONG now = GetTickCount64();
    if (checked && now - checked < 1000) return last;
    checked = now;
    last = MediaInfo();
    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioMeterInformation* meter = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) &&
        SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device))) {
        float peak = 0;
        if (SUCCEEDED(device->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr, (void**)&meter)) &&
            SUCCEEDED(meter->GetPeakValue(&peak)))
            last.playing = peak > .001f;   // post-mute: silence never blocks
        IAudioSessionManager2* manager = nullptr;
        IAudioSessionEnumerator* list = nullptr;
        int count = 0;
        if (last.playing && SUCCEEDED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**)&manager)) &&
            SUCCEEDED(manager->GetSessionEnumerator(&list)) && SUCCEEDED(list->GetCount(&count))) {
            for (int i = 0; i < count; ++i) {
                IAudioSessionControl* control = nullptr;
                IAudioSessionControl2* control2 = nullptr;
                IAudioMeterInformation* sessionMeter = nullptr;
                AudioSessionState state = AudioSessionStateInactive;
                float level = 0;
                if (SUCCEEDED(list->GetSession(i, &control)) && SUCCEEDED(control->QueryInterface(__uuidof(IAudioSessionControl2), (void**)&control2)) &&
                    control2->IsSystemSoundsSession() != S_OK && SUCCEEDED(control2->GetState(&state)) && state == AudioSessionStateActive &&
                    SUCCEEDED(control->QueryInterface(__uuidof(IAudioMeterInformation), (void**)&sessionMeter)) &&
                    SUCCEEDED(sessionMeter->GetPeakValue(&level)) && level > .001f) {
                    DWORD pid = 0;
                    control2->GetProcessId(&pid);
                    std::wstring exe = ProcessPath(pid);
                    std::vector<std::wstring> where = exe.empty() ? std::vector<std::wstring>() : MonitorsOfProgram(exe);
                    if (where.empty()) last.unattributed = true;
                    for (const std::wstring& d : where) if (!Contains(last.devices, d)) last.devices.push_back(d);
                }
                if (sessionMeter) sessionMeter->Release();
                if (control2) control2->Release();
                if (control) control->Release();
            }
        }
        if (list) list->Release();
        if (manager) manager->Release();
    }
    if (meter) meter->Release();
    if (device) device->Release();
    if (enumerator) enumerator->Release();
    return last;
}

static bool WindowCoversMonitor(const RECT& w, const RECT& m) {
    return w.left <= m.left && w.top <= m.top && w.right >= m.right && w.bottom >= m.bottom;
}
struct FullscreenInfo { bool all = false; std::vector<std::wstring> devices; };
// A fullscreen game, video or presentation in the foreground. D3D fullscreen and presentation mode have no single
// monitor, so they block every monitor.
static FullscreenInfo FullscreenState() {
    FullscreenInfo f;
    QUERY_USER_NOTIFICATION_STATE state;
    if (SUCCEEDED(SHQueryUserNotificationState(&state)) && (state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE))
        f.all = true;
    HWND fg = GetForegroundWindow();
    if (fg && IsWindowVisible(fg) && !IsIconic(fg)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(fg, &pid);
        wchar_t cls[64] = {};
        GetClassNameW(fg, cls, 64);
        bool shell = !wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd");
        RECT wr;
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof mi;
        if (pid != GetCurrentProcessId() && !shell && GetWindowRect(fg, &wr) &&
            GetMonitorInfoW(MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST), &mi) && WindowCoversMonitor(wr, mi.rcMonitor))
            f.devices.push_back(mi.szDevice);
    }
    return f;
}

// +1 when the session becomes locked or disconnected, -1 when it is usable again.
static int SessionEffect(WPARAM wp) {
    switch (wp) {
    case WTS_SESSION_LOCK: case WTS_REMOTE_DISCONNECT: case WTS_CONSOLE_DISCONNECT: return 1;
    case WTS_SESSION_UNLOCK: case WTS_REMOTE_CONNECT: case WTS_CONSOLE_CONNECT: return -1;
    }
    return 0;
}
static bool sessionBlocked;

// Everything that can keep the saver off, gathered once per tick.
struct Blockers {
    bool all = false, wake = false;
    MediaInfo media;
    FullscreenInfo fullscreen;
    std::wstring foreground;   // monitor holding the foreground window
};
static bool IsBlocked(const Cfg& c, const Blockers& b, const std::wstring& device) {
    if (b.all || b.fullscreen.all) return true;
    bool each = c.perMonitor;
    if (b.media.playing && (!(each && c.perMonitorMedia) || b.media.unattributed || Contains(b.media.devices, device))) return true;
    if (b.wake && (!each || device == b.foreground)) return true;
    if (!b.fullscreen.devices.empty() && (!each || Contains(b.fullscreen.devices, device))) return true;
    return false;
}
static bool DisplayKeptAwake();
static Blockers GetBlockers() {
    Blockers b;
    // A locked or disconnected session, or a Remote Desktop session, must never show a saver on its own.
    if (sessionBlocked || GetSystemMetrics(SM_REMOTESESSION)) { b.all = true; return b; }
    if (g.media) b.media = Media();
    if (g.wake) b.wake = DisplayKeptAwake();
    if (g.skipFullscreen) b.fullscreen = FullscreenState();
    if (HWND fg = GetForegroundWindow()) b.foreground = MonitorDeviceOf(fg);
    return b;
}

// ---------------------------------------------------------------- saver windows
static std::vector<HWND> savers;
static std::vector<std::wstring> saverDevice;   // monitor of each saver window
static std::vector<ULONGLONG> saverStart;       // HiMs() when each window appeared
static Cfg active;
static bool manual;
// Millisecond clock with real resolution; GetTickCount64 only ticks every ~15.6 ms, which makes motion stutter.
static ULONGLONG HiMs() {
    static LARGE_INTEGER freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
    LARGE_INTEGER n;
    QueryPerformanceCounter(&n);
    return (ULONGLONG)(n.QuadPart * 1000 / freq.QuadPart);
}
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
    for (int i = 0; i < 600; ++i)
        stars.push_back({rand() / (float)RAND_MAX, rand() / (float)RAND_MAX, .015f + .075f * rand() / RAND_MAX});
}

// Gamepads never reset the system idle timer, so poll XInput and count real activity as input.
static DWORD controllerTick;
static void PollControllers() {
    typedef DWORD(WINAPI* GetState)(DWORD, void*);
    static GetState get;
    static bool tried;
    if (!tried) {
        tried = true;
        if (HMODULE m = LoadLibraryW(L"xinput1_4.dll")) get = (GetState)GetProcAddress(m, "XInputGetState");
    }
    if (!get) return;
    struct State { DWORD packet; WORD buttons; BYTE left, right; SHORT lx, ly, rx, ry; };
    for (DWORD i = 0; i < 4; ++i) {
        State state;
        if (get(i, &state) != ERROR_SUCCESS) continue;
        if (state.buttons || state.left > 40 || state.right > 40 || abs(state.lx) > 9000 || abs(state.ly) > 9000 ||
            abs(state.rx) > 9000 || abs(state.ry) > 9000)
            controllerTick = GetTickCount();
    }
}
static DWORD LastInput() {
    LASTINPUTINFO info = {sizeof info};
    DWORD system = GetLastInputInfo(&info) ? info.dwTime : 0;
    PollControllers();
    if (!controllerTick) return system;
    DWORD now = GetTickCount();
    return now - controllerTick < now - system ? controllerTick : system;   // wrap-safe: compare ages
}

// Apps such as video players and games ask Windows to keep the display on; that is a better "busy" signal than input.
static bool DisplayKeptAwake() {
    EXECUTION_STATE state = 0;
    return CallNtPowerInformation(SystemExecutionState, nullptr, 0, &state, sizeof state) == 0 && (state & ES_DISPLAY_REQUIRED);
}
static DWORD IdleSeconds() { return (GetTickCount() - LastInput()) / 1000; }

// Smooth 0..1 oscillation (freq in cycles per second). It starts mid-way and eases at both ends.
static double Wave(double t, double freq) { return .5 + .5 * sin(6.283185307179586 * freq * t); }

// Draw one frame of a saver into a w x h surface. Used by the saver windows and the settings preview.
static void DrawSaver(HDC mem, int w, int h, const Cfg& c, Pic& pic, ULONGLONG elapsed) {
    Graphics gr(mem);
    gr.Clear(Color(255, 0, 0, 0));
    double t = elapsed / 1000.0;
    auto shade = [&](int r, int green, int blue) {
        double k = c.brightness / 50.0;   // 50% is the built-in colour
        return Color(255, (BYTE)min(255.0, r * k), (BYTE)min(255.0, green * k), (BYTE)min(255.0, blue * k));
    };
    if (c.style == 1) {
        SolidBrush brush(shade(75, 90, 110));
        double speedFactor = c.starSpeed / 50.0;
        size_t count = min(stars.size(), (size_t)c.starCount);
        for (size_t i = 0; i < count; ++i) {
            const Star& s = stars[i];
            int size = s.speed > .06f ? 2 : 1;
            gr.FillRectangle(&brush, (int)(w * s.x), (int)(h * fmod(s.y + s.speed * speedFactor * t, 1.0)), size, size);
        }
    } else if (c.style == 2) {
        static const BYTE tints[7][3] = {{90, 96, 108}, {190, 190, 190}, {60, 110, 200}, {60, 160, 90},
                                         {210, 150, 50}, {190, 70, 70}, {150, 90, 200}};
        wchar_t text[32], date[64] = L"";
        SYSTEMTIME now;
        GetLocalTime(&now);
        if (c.clock24) {
            if (c.clockSeconds) swprintf_s(text, L"%02d:%02d:%02d", now.wHour, now.wMinute, now.wSecond);
            else swprintf_s(text, L"%02d:%02d", now.wHour, now.wMinute);
        } else {
            int hour = now.wHour % 12 ? now.wHour % 12 : 12;
            const wchar_t* half = now.wHour < 12 ? L"AM" : L"PM";
            if (c.clockSeconds) swprintf_s(text, L"%d:%02d:%02d %s", hour, now.wMinute, now.wSecond, half);
            else swprintf_s(text, L"%d:%02d %s", hour, now.wMinute, half);
        }
        if (c.clockDate) GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &now, nullptr, date, 64, nullptr);
        FontFamily requested(c.clockFont.c_str());
        const FontFamily* family = requested.IsAvailable() ? &requested : FontFamily::GenericSansSerif();
        REAL px = (REAL)max(12.0, min(w, h) / 12.0 * c.clockSize / 100.0);
        Font font(family, px, FontStyleRegular, UnitPixel);
        Font dateFont(family, px * .35f, FontStyleRegular, UnitPixel);
        const BYTE* tint = tints[std::clamp(c.clockColor, 0, 6)];
        SolidBrush brush(shade(tint[0], tint[1], tint[2]));
        // Text is filled as a path so it lands on exact sub-pixel positions; a fixed-width template keeps the
        // box from changing size as digits change.
        gr.SetSmoothingMode(SmoothingModeAntiAlias);
        gr.SetPixelOffsetMode(PixelOffsetModeHighQuality);
        StringFormat fmt(StringFormat::GenericTypographic());
        std::wstring tmpl = text;
        for (wchar_t& ch : tmpl) if (ch >= L'1' && ch <= L'9') ch = L'0';
        RectF box, dbox(0, 0, 0, 0);
        gr.MeasureString(tmpl.c_str(), -1, &font, PointF(0, 0), &fmt, &box);
        if (c.clockDate) gr.MeasureString(date, -1, &dateFont, PointF(0, 0), &fmt, &dbox);
        float gap = c.clockDate ? px * .12f : 0.f;
        float bw = max(box.Width, dbox.Width), bh = box.Height + gap + (c.clockDate ? dbox.Height : 0.f);
        double rate = c.clockSpeed * .00067;   // 30 -> a sweep every ~50 s
        float x = c.clockMove ? (float)(max(0.f, w - bw) * Wave(t, rate)) : (w - bw) / 2;
        float y = c.clockMove ? (float)(max(0.f, h - bh) * Wave(t, rate * 1.35)) : (h - bh) / 2;
        auto put = [&](const wchar_t* str, REAL size, float left, float top) {
            GraphicsPath path;
            path.AddString(str, -1, family, FontStyleRegular, size, PointF(left, top), &fmt);
            gr.FillPath(&brush, &path);
        };
        put(text, px, x + (bw - box.Width) / 2, y);
        if (c.clockDate) put(date, px * .35f, x + (bw - dbox.Width) / 2, y + box.Height + gap);
    } else if (c.style == 3 && pic.img) {
        if (!pic.delays.empty()) {
            UINT at = (UINT)(elapsed % pic.total), frame = 0;
            while (frame + 1 < pic.delays.size() && at >= pic.delays[frame]) at -= pic.delays[frame++];
            pic.img->SelectActiveFrame(&pic.dim, frame);
        }
        double fit = c.drift ? .9 : 1.0;
        double sw = w * fit / pic.img->GetWidth(), sh = h * fit / pic.img->GetHeight();
        double scale = c.fill ? max(sw, sh) : min(sw, sh);
        float iw = (float)(pic.img->GetWidth() * scale), ih = (float)(pic.img->GetHeight() * scale);
        double rate = c.driftSpeed * .0016;   // 30 -> one sweep every ~21 s, 100 -> every ~6 s
        float x = c.drift ? (float)((w - iw) * Wave(t, rate)) : (w - iw) / 2;
        float y = c.drift ? (float)((h - ih) * Wave(t, rate * 1.37)) : (h - ih) / 2;
        float v = c.brightness / 100.f;
        ColorMatrix matrix = {v, 0, 0, 0, 0,  0, v, 0, 0, 0,  0, 0, v, 0, 0,  0, 0, 0, 1, 0,  0, 0, 0, 0, 1};
        ImageAttributes attributes;
        attributes.SetColorMatrix(&matrix);
        attributes.SetWrapMode(WrapModeTileFlipXY);
        gr.SetInterpolationMode(InterpolationModeHighQualityBilinear);
        gr.DrawImage(pic.img, RectF(x, y, iw, ih), 0.f, 0.f, (REAL)pic.img->GetWidth(), (REAL)pic.img->GetHeight(),
                     UnitPixel, &attributes);
    }
    if (c.fade > 0 && elapsed < (ULONGLONG)c.fade * 1000) {   // fade in from black
        int alpha = 255 - (int)(255 * elapsed / (c.fade * 1000.0));
        SolidBrush veil(Color(alpha, 0, 0, 0));
        gr.FillRectangle(&veil, 0, 0, w, h);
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

static ULONGLONG SaverStart(HWND hwnd) {
    for (size_t i = 0; i < savers.size(); ++i) if (savers[i] == hwnd) return saverStart[i];
    return HiMs();
}
static void PaintSaver(HWND hwnd) { PaintWindow(hwnd, active, saverPic, HiMs() - SaverStart(hwnd)); }

static LRESULT CALLBACK SaverProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: PaintSaver(hwnd); return 0;
    case WM_TIMER: InvalidateRect(hwnd, nullptr, FALSE); return 0;
    case WM_SETCURSOR: SetCursor(nullptr); return TRUE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void EndSaver() {
    saverPic.Free();
    Log("saver stopped");
    RefreshTray();
}
static void StopSaver() {
    if (savers.empty()) return;
    for (HWND w : savers) DestroyWindow(w);
    savers.clear();
    saverDevice.clear();
    saverStart.clear();
    EndSaver();
}
static int SaverOn(const std::wstring& device) {
    for (size_t i = 0; i < saverDevice.size(); ++i) if (saverDevice[i] == device) return (int)i;
    return -1;
}
static void StopMonitor(const std::wstring& device) {
    int i = SaverOn(device);
    if (i < 0) return;
    DestroyWindow(savers[i]);
    savers.erase(savers.begin() + i);
    saverDevice.erase(saverDevice.begin() + i);
    saverStart.erase(saverStart.begin() + i);
    if (savers.empty()) EndSaver();
    else Log("saver stopped on one monitor");
}

// Prepare the shared state before the first saver window appears.
static bool BeginSaver(bool isManual, const Cfg& c) {
    active = c;
    if (active.style == 3) saverPic.Load(active.image);
    if (active.style == 3 && !saverPic.img) {
        if (isManual) MessageBoxW(hSettings, L"Choose a readable image or GIF first.", L"PixelWard", MB_ICONWARNING);
        return false;
    }
    manual = isManual;
    return true;
}
static bool AddSaverWindow(const Mon& m) {
    UINT interval = active.style == 1 ? 40 : active.style == 2 ? 16 : (active.style == 3 && active.drift) ? 16 : 0;
    if (!interval && (!saverPic.delays.empty() || (active.fade > 0 && active.style != 0))) interval = 33;
    HWND w = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"PixelWardSaver", L"PixelWard",
                             WS_POPUP, m.rc.left - active.edge, m.rc.top - active.edge, m.rc.right - m.rc.left + 2 * active.edge,
                             m.rc.bottom - m.rc.top + 2 * active.edge,
                             nullptr, nullptr, hInst, nullptr);
    if (!w) return false;
    savers.push_back(w);
    saverDevice.push_back(m.name);
    saverStart.push_back(HiMs());
    ShowWindow(w, SW_SHOWNOACTIVATE);
    if (interval) SetTimer(w, 1, interval, nullptr);
    return true;
}

// Covers every enabled monitor (manual start, or idle start without per-monitor timers).
static bool StartSaver(bool isManual, const Cfg& c) {
    if (!savers.empty()) return false;
    if (!BeginSaver(isManual, c)) return false;
    for (const Mon& m : Monitors())
        if (Enabled(active, m.name)) AddSaverWindow(m);
    if (savers.empty()) { saverPic.Free(); return false; }
    Log("saver started on %d monitors (%s)", (int)savers.size(), isManual ? "manual" : "idle");
    RefreshTray();
    return true;
}
// Per-monitor mode: cover one monitor at a time.
static bool StartMonitor(const Mon& m) {
    if (SaverOn(m.name) >= 0) return false;
    if (savers.empty() && !BeginSaver(false, g)) return false;
    if (!AddSaverWindow(m)) {
        if (savers.empty()) saverPic.Free();
        return false;
    }
    Log("saver started on one monitor");
    RefreshTray();
    return true;
}

static void Toggle() {
    if (!savers.empty()) StopSaver();
    else StartSaver(true, g);
}

// Which monitors did the user just use? The mouse counts for the monitor under the cursor. Keyboard, clicks and
// gamepads count for the cursor monitor and for the monitor of the focused window.
static std::vector<std::wstring> AttributeInput(bool moved, bool typed, const std::wstring& cursor, const std::wstring& focus) {
    std::vector<std::wstring> out;
    if (moved || typed) out.push_back(cursor);
    if (typed && !moved && !focus.empty() && focus != cursor) out.push_back(focus);
    return out;
}
static std::vector<std::wstring> ActivityDevices() {
    static DWORD seenInput = LastInput();
    static POINT seenCursor = [] { POINT p; GetCursorPos(&p); return p; }();
    DWORD input = LastInput();
    POINT cursor;
    GetCursorPos(&cursor);
    bool moved = cursor.x != seenCursor.x || cursor.y != seenCursor.y, typed = input != seenInput;
    seenInput = input;
    seenCursor = cursor;
    if (!moved && !typed) return {};
    HWND fg = GetForegroundWindow();
    return AttributeInput(moved, typed, MonitorDeviceAt(cursor), fg ? MonitorDeviceOf(fg) : L"");
}

static std::map<std::wstring, ULONGLONG> lastActive;
static void ResetActivity() { lastActive.clear(); }
static void AutoUpdateTick(ULONGLONG now);

static void Tick() {
    ULONGLONG now = GetTickCount64();
    std::vector<std::wstring> acted = ActivityDevices();
    AutoUpdateTick(now);
    Blockers blockers = GetBlockers();
    if (!g.perMonitor) {
        if (!savers.empty()) {
            if (HiMs() - saverStart[0] >= 1000 && !acted.empty()) return StopSaver();   // ignore the input that started it
            if (!manual && IsBlocked(g, blockers, L"")) StopSaver();
            return;
        }
        if (IdleSeconds() >= (DWORD)g.idle && !IsBlocked(g, blockers, L"")) StartSaver(false, g);
        return;
    }
    if (manual && !savers.empty()) {
        if (HiMs() - saverStart[0] >= 1000 && !acted.empty()) StopSaver();
        return;
    }
    for (const std::wstring& d : acted) lastActive[d] = now;
    for (const Mon& m : Monitors()) {
        if (!Enabled(g, m.name)) { StopMonitor(m.name); continue; }
        auto seen = lastActive.emplace(m.name, now);
        int at = SaverOn(m.name);
        if (at >= 0) {
            if ((HiMs() - saverStart[at] >= 1000 && Contains(acted, m.name)) || IsBlocked(g, blockers, m.name)) StopMonitor(m.name);
        } else if (now - seen.first->second >= (ULONGLONG)g.idle * 1000 && !IsBlocked(g, blockers, m.name)) {
            StartMonitor(m);
        }
    }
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
        result = ParseManifest(std::string(data.begin(), data.end()), PIXELWARD_VERSION, &update.version, &update.sha);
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

static void UpdateBalloon(const std::wstring& text);
static bool silentCheck;
// A background check only speaks up when a newer version exists, and then as a tray balloon, never a dialog.
static void AutoUpdateTick(ULONGLONG now) {
    static ULONGLONG next = now + 60 * 1000;
    if (!g.autoUpdate || updating || now < next || GetEnvironmentVariableW(L"PIXELWARD_HOME", nullptr, 0)) return;
    next = now + 24ull * 3600 * 1000;
    silentCheck = true;
    CheckForUpdates();
    if (!updating) silentCheck = false;
}

static void OnChecked(int result) {
    if (silentCheck) {
        silentCheck = false;
        updating = false;
        if (result == 4)
            UpdateBalloon(L"PixelWard " + std::wstring(update.version.begin(), update.version.end()) +
                          L" is available. Right-click the tray icon and choose Check for updates.");
        return;
    }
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
static void UpdateBalloon(const std::wstring& text) {
    if (!nid.cbSize) return;
    NOTIFYICONDATAW n = nid;
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(n.szInfoTitle, L"PixelWard update", _TRUNCATE);
    wcsncpy_s(n.szInfo, text.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &n);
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
       ID_HOTKEY, ID_RISK, ID_APPLY, ID_OPENCFG, ID_UPDATES, ID_CLOSE, ID_PREVIEW, ID_SPEED, ID_SPEEDVAL, ID_PREVIEWBTN, ID_FILL, ID_CLOCK24, ID_CLOCKSEC, ID_WAKE, ID_EDGE, ID_EDGESPIN,
       ID_STARS, ID_STARSVAL, ID_STARSPD, ID_STARSPDVAL, ID_CSIZE, ID_CSIZEVAL, ID_FADE, ID_FADEVAL,
       ID_CDATE, ID_CMOVE, ID_CSPEED, ID_CSPEEDVAL, ID_CFONT, ID_CCOLOR, ID_PERMON, ID_PERAUDIO, ID_FULLSCREEN, ID_AUTOUPDATE,
       ID_STYLE0 = 150, ID_MONITOR = 200, ID_HEAD = 300, ID_GRAY, ID_TEXT };
static COLORREF BG = RGB(30, 31, 34), PANEL = RGB(43, 45, 49), TEXTC = RGB(226, 228, 231), GRAYC = RGB(137, 141, 148),
                      BLUE = RGB(79, 142, 247), ACCENT = RGB(47, 107, 235), BUTTON = RGB(52, 54, 59), EDGE = RGB(78, 80, 86);
static COLORREF GOOD = RGB(76, 200, 120), WARN = RGB(240, 180, 60), BAD = RGB(235, 90, 90);
static bool highContrast;
// Follow the user's colors when Windows high contrast is on, instead of the built-in dark theme.
static void ApplyPalette() {
    HIGHCONTRASTW hc = {sizeof hc};
    highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
    if (!highContrast) return;
    BG = PANEL = GetSysColor(COLOR_WINDOW);
    TEXTC = GetSysColor(COLOR_WINDOWTEXT);
    GRAYC = GetSysColor(COLOR_GRAYTEXT);
    BLUE = GetSysColor(COLOR_HOTLIGHT);
    ACCENT = GetSysColor(COLOR_HIGHLIGHT);
    BUTTON = GetSysColor(COLOR_BTNFACE);
    EDGE = GetSysColor(COLOR_WINDOWTEXT);
    GOOD = WARN = BAD = GetSysColor(COLOR_WINDOWTEXT);   // the risk text itself says Low, Moderate or High
}
static HBRUSH bgBrush, editBrush;
static int dpi = 96;
static HFONT uiFont, boldFont;
static COLORREF riskColor = GOOD;
static bool checks[512];
static int curStyle;
static std::vector<HWND> headings;
static ULONGLONG previewStart;
static int S(int v) { return MulDiv(v, dpi, 96); }
static bool IsCheck(int id) {
    return id == ID_DRIFT || id == ID_MEDIA || id == ID_DEBUG || id == ID_STARTUP || id == ID_FILL || id == ID_CLOCK24 ||
           id == ID_CLOCKSEC || id == ID_CDATE || id == ID_CMOVE || id == ID_WAKE ||
           id == ID_PERMON || id == ID_PERAUDIO || id == ID_FULLSCREEN || id == ID_AUTOUPDATE || (id >= ID_MONITOR && id < ID_HEAD);
}
static std::vector<HWND> grpBright, grpCustom, grpStars, grpClock;
static const wchar_t* Suffix(int id) { return id == ID_BRIGHT || id == ID_CSIZE ? L"%" : id == ID_FADE ? L" s" : L""; }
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
    if (hSettings) {
        InvalidateRect(GetDlgItem(hSettings, id), nullptr, FALSE);
        NotifyWinEvent(EVENT_OBJECT_STATECHANGE, GetDlgItem(hSettings, id), OBJID_CLIENT, CHILDID_SELF);
    }
}
static int SliderPos(int id) { return (int)SendDlgItemMessageW(hSettings, id, TBM_GETPOS, 0, 0); }
static void SetSlider(int id, int v) {
    SendDlgItemMessageW(hSettings, id, TBM_SETPOS, TRUE, v);
    SetDlgItemTextW(hSettings, id + 1, (std::to_wstring(v) + Suffix(id)).c_str());
}
// Controls below the per-style options. They sit at fixed design positions (sized for the tallest style, the
// clock) and are moved up when the selected style needs less room, so the window has no dead space.
static const int FLOW_BASE = 290;                 // design y of the first control in the flowing block
static std::vector<std::pair<HWND, int>> flow;    // control and its design y
static std::vector<std::pair<HWND, int>> footer;  // bottom-row buttons and their design y offset from the block end
static int leftColumnEnd;
static void MoveY(HWND h, int y) {
    RECT r;
    GetWindowRect(h, &r);
    POINT p = {r.left, r.top};
    ScreenToClient(hSettings, &p);
    SetWindowPos(h, nullptr, p.x, S(y), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}
static void Relayout() {
    if (!hSettings || flow.empty()) return;
    static const int optionsEnd[4] = {80, 194, 276, 250};   // black, starfield, clock, custom
    int shift = optionsEnd[curStyle < 0 || curStyle > 3 ? 2 : curStyle] + 14 - FLOW_BASE;
    for (auto& f : flow) MoveY(f.first, f.second + shift);
    int blockEnd = 594 + shift;                              // end of the disclaimer text
    int bottom = max(blockEnd + 26, leftColumnEnd);
    for (auto& f : footer) MoveY(f.first, bottom + f.second);
    RECT rc = {0, 0, S(720), S(bottom + 60)};
    AdjustWindowRectExForDpi(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, 0, dpi);
    SetWindowPos(hSettings, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}
static void ShowGroups() {
    auto show = [](std::vector<HWND>& v, bool on) { for (HWND h : v) ShowWindow(h, on ? SW_SHOW : SW_HIDE); };
    show(grpBright, curStyle != 0);
    show(grpCustom, curStyle == 3);
    show(grpStars, curStyle == 1);
    show(grpClock, curStyle == 2);
    Relayout();
}
static int Brightness() { return (int)SendDlgItemMessageW(hSettings, ID_BRIGHT, TBM_GETPOS, 0, 0); }

// Read the controls without validating them (also drives the live preview).
static Cfg ControlsCfg() {
    Cfg c = g;
    if (!Ready()) return c;
    BOOL ok;
    c.idle = GetDlgItemInt(hSettings, ID_IDLE, &ok, FALSE);
    c.brightness = Brightness();
    c.driftSpeed = SliderPos(ID_SPEED);
    c.starCount = SliderPos(ID_STARS);
    c.starSpeed = SliderPos(ID_STARSPD);
    c.clockSize = SliderPos(ID_CSIZE);
    c.fade = SliderPos(ID_FADE);
    c.clockSpeed = SliderPos(ID_CSPEED);
    c.clockColor = std::max(0, (int)SendDlgItemMessageW(hSettings, ID_CCOLOR, CB_GETCURSEL, 0, 0));
    { std::wstring font = Text(ID_CFONT); if (!font.empty()) c.clockFont = font; }
    c.edge = GetDlgItemInt(hSettings, ID_EDGE, &ok, FALSE);
    c.style = curStyle;
    c.image = Text(ID_PATH);
    c.drift = Checked(ID_DRIFT);
    c.fill = Checked(ID_FILL);
    c.clock24 = Checked(ID_CLOCK24);
    c.clockSeconds = Checked(ID_CLOCKSEC);
    c.clockDate = Checked(ID_CDATE);
    c.clockMove = Checked(ID_CMOVE);
    c.wake = Checked(ID_WAKE);
    c.perMonitor = Checked(ID_PERMON);
    c.perMonitorMedia = Checked(ID_PERAUDIO);
    c.skipFullscreen = Checked(ID_FULLSCREEN);
    c.autoUpdate = Checked(ID_AUTOUPDATE);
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
    if (c.edge > 32) return fail(L"Edge compensation must be between 0 and 32 pixels.");
    UINT mods, vk;
    if (!ParseHotkey(c.hotkey, &mods, &vk))
        return fail(L"Use a shortcut such as Ctrl+Alt+O (modifier plus letter, digit or F1-F24), or leave it empty.");
    if (c.style == 3) {
        Image test(c.image.c_str());
        if (test.GetLastStatus() != Ok) return fail(L"Select a readable image or GIF.");
    }
    return true;
}

// Apply is only available while the controls differ from the saved settings.
static void UpdateApply() {
    if (!Ready()) return;
    // Per-monitor audio only means something with per-monitor idle timers, so it stays greyed out until that is on.
    HWND audio = GetDlgItem(hSettings, ID_PERAUDIO);
    if ((IsWindowEnabled(audio) != FALSE) != Checked(ID_PERMON)) EnableWindow(audio, Checked(ID_PERMON));
    HWND button = GetDlgItem(hSettings, ID_APPLY);
    bool dirty = !(ControlsCfg() == g);
    if ((IsWindowEnabled(button) != FALSE) != dirty) EnableWindow(button, dirty);
    InvalidateRect(button, nullptr, FALSE);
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
    SetSlider(ID_BRIGHT, g.brightness);
    SetSlider(ID_SPEED, g.driftSpeed);
    SetSlider(ID_STARS, g.starCount);
    SetSlider(ID_STARSPD, g.starSpeed);
    SetSlider(ID_CSIZE, g.clockSize);
    SetSlider(ID_FADE, g.fade);
    SetSlider(ID_CSPEED, g.clockSpeed);
    SendDlgItemMessageW(hSettings, ID_CCOLOR, CB_SETCURSEL, g.clockColor, 0);
    {
        LRESULT at = SendDlgItemMessageW(hSettings, ID_CFONT, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)g.clockFont.c_str());
        if (at == CB_ERR) at = SendDlgItemMessageW(hSettings, ID_CFONT, CB_ADDSTRING, 0, (LPARAM)g.clockFont.c_str());
        SendDlgItemMessageW(hSettings, ID_CFONT, CB_SETCURSEL, at, 0);
    }
    SetDlgItemInt(hSettings, ID_EDGE, g.edge, FALSE);
    SetDlgItemTextW(hSettings, ID_PATH, g.image.c_str());
    SetDlgItemTextW(hSettings, ID_HOTKEY, g.hotkey.c_str());
    curStyle = g.style;
    for (int i = 0; i < 4; ++i) InvalidateRect(GetDlgItem(hSettings, ID_STYLE0 + i), nullptr, FALSE);
    SetCheck(ID_DRIFT, g.drift);
    SetCheck(ID_FILL, g.fill);
    SetCheck(ID_CLOCK24, g.clock24);
    SetCheck(ID_CLOCKSEC, g.clockSeconds);
    SetCheck(ID_CDATE, g.clockDate);
    SetCheck(ID_CMOVE, g.clockMove);
    SetCheck(ID_WAKE, g.wake);
    SetCheck(ID_PERMON, g.perMonitor);
    SetCheck(ID_PERAUDIO, g.perMonitorMedia);
    SetCheck(ID_FULLSCREEN, g.skipFullscreen);
    SetCheck(ID_AUTOUPDATE, g.autoUpdate);
    SetCheck(ID_MEDIA, g.media);
    SetCheck(ID_DEBUG, g.debug);
    SetCheck(ID_STARTUP, g.startup);
    std::vector<Mon> monitors = Monitors();
    for (size_t i = 0; i < monitors.size(); ++i) SetCheck(ID_MONITOR + (int)i, Enabled(g, monitors[i].name));
    ShowGroups();
    UpdateRisk();
    UpdateApply();
}

static void ApplySettings() {
    Cfg c;
    if (!ReadControls(c, true)) return;
    g = c;
    debugLog = g.debug;
    if (!SaveConfig(g)) MessageBoxW(hSettings, L"Could not save settings.", L"PixelWard", MB_ICONWARNING);
    SetStartup(g.startup);
    RegisterToggleKey(hMain, g.hotkey, true);
    UpdateApply();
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

// The checkboxes and style buttons are drawn by hand, so Windows would report them as plain push buttons.
// This wrapper tells screen readers what they really are (check box or radio button) and whether they are on.
class AccessibleButton : public IAccessible {
    LONG refs = 1;
    IAccessible* inner;
    HWND hwnd;
    bool IsRadio() const { int id = GetDlgCtrlID(hwnd); return id >= ID_STYLE0 && id < ID_STYLE0 + 4; }
    bool IsOn() const { int id = GetDlgCtrlID(hwnd); return IsRadio() ? curStyle == id - ID_STYLE0 : checks[id]; }
public:
    AccessibleButton(IAccessible* i, HWND h) : inner(i), hwnd(h) {}
    ~AccessibleButton() { inner->Release(); }
    STDMETHODIMP QueryInterface(REFIID riid, void** out) override {
        if (riid == IID_IUnknown || riid == IID_IDispatch || riid == IID_IAccessible) { *out = static_cast<IAccessible*>(this); AddRef(); return S_OK; }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs); }
    STDMETHODIMP_(ULONG) Release() override { ULONG r = InterlockedDecrement(&refs); if (!r) delete this; return r; }
    STDMETHODIMP GetTypeInfoCount(UINT* n) override { return inner->GetTypeInfoCount(n); }
    STDMETHODIMP GetTypeInfo(UINT i, LCID l, ITypeInfo** t) override { return inner->GetTypeInfo(i, l, t); }
    STDMETHODIMP GetIDsOfNames(REFIID r, LPOLESTR* n, UINT c, LCID l, DISPID* d) override { return inner->GetIDsOfNames(r, n, c, l, d); }
    STDMETHODIMP Invoke(DISPID id, REFIID r, LCID l, WORD f, DISPPARAMS* p, VARIANT* v, EXCEPINFO* e, UINT* u) override { return inner->Invoke(id, r, l, f, p, v, e, u); }
    STDMETHODIMP get_accParent(IDispatch** p) override { return inner->get_accParent(p); }
    STDMETHODIMP get_accChildCount(long* n) override { return inner->get_accChildCount(n); }
    STDMETHODIMP get_accChild(VARIANT v, IDispatch** p) override { return inner->get_accChild(v, p); }
    STDMETHODIMP get_accName(VARIANT v, BSTR* n) override { return inner->get_accName(v, n); }
    STDMETHODIMP get_accValue(VARIANT v, BSTR* n) override { return inner->get_accValue(v, n); }
    STDMETHODIMP get_accDescription(VARIANT v, BSTR* n) override { return inner->get_accDescription(v, n); }
    STDMETHODIMP get_accRole(VARIANT v, VARIANT* r) override {
        if (v.vt == VT_I4 && v.lVal == CHILDID_SELF) {
            r->vt = VT_I4;
            r->lVal = IsRadio() ? ROLE_SYSTEM_RADIOBUTTON : ROLE_SYSTEM_CHECKBUTTON;
            return S_OK;
        }
        return inner->get_accRole(v, r);
    }
    STDMETHODIMP get_accState(VARIANT v, VARIANT* st) override {
        HRESULT hr = inner->get_accState(v, st);
        if (SUCCEEDED(hr) && v.vt == VT_I4 && v.lVal == CHILDID_SELF && st->vt == VT_I4) {
            if (IsOn()) st->lVal |= STATE_SYSTEM_CHECKED;
            if (!IsWindowEnabled(hwnd)) st->lVal |= STATE_SYSTEM_UNAVAILABLE;
        }
        return hr;
    }
    STDMETHODIMP get_accHelp(VARIANT v, BSTR* n) override { return inner->get_accHelp(v, n); }
    STDMETHODIMP get_accHelpTopic(BSTR* f, VARIANT v, long* id) override { return inner->get_accHelpTopic(f, v, id); }
    STDMETHODIMP get_accKeyboardShortcut(VARIANT v, BSTR* n) override { return inner->get_accKeyboardShortcut(v, n); }
    STDMETHODIMP get_accFocus(VARIANT* v) override { return inner->get_accFocus(v); }
    STDMETHODIMP get_accSelection(VARIANT* v) override { return inner->get_accSelection(v); }
    STDMETHODIMP get_accDefaultAction(VARIANT v, BSTR* n) override { return inner->get_accDefaultAction(v, n); }
    STDMETHODIMP accSelect(long f, VARIANT v) override { return inner->accSelect(f, v); }
    STDMETHODIMP accLocation(long* l, long* t, long* w, long* h, VARIANT v) override { return inner->accLocation(l, t, w, h, v); }
    STDMETHODIMP accNavigate(long d, VARIANT s, VARIANT* e) override { return inner->accNavigate(d, s, e); }
    STDMETHODIMP accHitTest(long x, long y, VARIANT* v) override { return inner->accHitTest(x, y, v); }
    STDMETHODIMP accDoDefaultAction(VARIANT v) override { return inner->accDoDefaultAction(v); }
    STDMETHODIMP put_accName(VARIANT v, BSTR n) override { return inner->put_accName(v, n); }
    STDMETHODIMP put_accValue(VARIANT v, BSTR n) override { return inner->put_accValue(v, n); }
};
static LRESULT CALLBACK AccessibleButtonProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_GETOBJECT && (LONG)lp == OBJID_CLIENT) {
        IAccessible* inner = nullptr;
        if (SUCCEEDED(CreateStdAccessibleObject(hwnd, OBJID_CLIENT, IID_PPV_ARGS(&inner))) && inner) {
            AccessibleButton* wrapper = new AccessibleButton(inner, hwnd);
            LRESULT result = LresultFromObject(IID_IAccessible, wp, wrapper);
            wrapper->Release();
            return result;
        }
    }
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, AccessibleButtonProc, 1);
    return DefSubclassProc(hwnd, msg, wp, lp);
}

static void DrawButton(const DRAWITEMSTRUCT* d) {
    int id = (int)d->CtlID;
    bool pressed = d->itemState & ODS_SELECTED, focus = d->itemState & ODS_FOCUS, disabled = d->itemState & ODS_DISABLED;
    bool check = IsCheck(id);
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
        if (checks[id]) RoundFill(gr, r, (REAL)S(4), disabled ? Col(RGB(50, 66, 104)) : Col(ACCENT));
        else {
            RoundFill(gr, r, (REAL)S(4), Col(disabled ? RGB(58, 60, 65) : EDGE));
            RoundFill(gr, RectF(r.X + 1, r.Y + 1, r.Width - 2, r.Height - 2), (REAL)S(4), Col(disabled ? BG : PANEL));
        }
        if (checks[id]) {
            Pen pen(disabled ? Color(255, 150, 155, 165) : Color(255, 255, 255, 255), (REAL)max(2, S(2)));
            pen.SetLineJoin(LineJoinRound);
            pen.SetStartCap(LineCapRound);
            pen.SetEndCap(LineCapRound);
            PointF points[3] = {PointF(r.X + box * .25f, r.Y + box * .52f), PointF(r.X + box * .43f, r.Y + box * .70f),
                                PointF(r.X + box * .76f, r.Y + box * .30f)};
            gr.DrawLines(&pen, points, 3);
        }
        RECT t = rc;
        t.left += (LONG)box + S(10);
        SetTextColor(dc, disabled ? RGB(95, 98, 105) : TEXTC);
        DrawTextW(dc, text, -1, &t, DT_VCENTER | DT_SINGLELINE | DT_LEFT);
        if (focus && !disabled) DrawFocusRect(dc, &t);
    } else {
        COLORREF fill = style ? (curStyle == id - ID_STYLE0 ? ACCENT : BUTTON) : (id == ID_APPLY ? ACCENT : BUTTON);
        if (pressed) fill = RGB(GetRValue(fill) * 3 / 4, GetGValue(fill) * 3 / 4, GetBValue(fill) * 3 / 4);
        if (disabled) fill = RGB(38, 39, 43);
        RoundFill(gr, RectF(.5f, .5f, (REAL)(rc.right - rc.left - 1), (REAL)(rc.bottom - rc.top - 1)), (REAL)S(5), Col(fill));
        SetTextColor(dc, disabled ? RGB(95, 98, 105) : RGB(255, 255, 255));
        DrawTextW(dc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (focus && !disabled) {
            RECT f = rc;
            InflateRect(&f, -S(3), -S(3));
            DrawFocusRect(dc, &f);
        }
    }
}

static LRESULT CALLBACK PreviewProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: SetTimer(hwnd, 1, 20, nullptr); return 0;
    case WM_TIMER: InvalidateRect(hwnd, nullptr, FALSE); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        Cfg c = ControlsCfg();
        c.fade = 0;
        if (c.style == 3 && previewPic.path != c.image) previewPic.Load(c.image);
        PaintWindow(hwnd, c, previewPic, HiMs() - previewStart);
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
        previewStart = HiMs();
        BOOL dark = !highContrast;
        DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                     GetSystemMetricsForDpi(SM_CXICON, dpi), GetSystemMetricsForDpi(SM_CYICON, dpi), LR_DEFAULTCOLOR));
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                     GetSystemMetricsForDpi(SM_CXSMICON, dpi), GetSystemMetricsForDpi(SM_CYSMICON, dpi), LR_DEFAULTCOLOR));
        headings.clear();
        flow.clear();
        footer.clear();
        grpBright.clear();
        grpCustom.clear();
        grpStars.clear();
        grpClock.clear();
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
            return child(L"BUTTON", text, WS_TABSTOP | BS_OWNERDRAW, x, y, w, h, id);
        };
        auto checkbox = [&](const wchar_t* text, int x, int y, int w, int id) {
            return child(L"BUTTON", text, WS_TABSTOP | BS_OWNERDRAW, x, y, w, 24, id);
        };
        auto slider = [&](std::vector<HWND>& group, const wchar_t* text, int y, int id, int lo, int hi) {
            group.push_back(label(text, 384, y + 4, 90));
            HWND bar = child(TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 474, y, 170, 28, id);
            SendMessageW(bar, TBM_SETRANGE, TRUE, MAKELONG(lo, hi));
            SetWindowTheme(bar, L"DarkMode_Explorer", nullptr);
            group.push_back(bar);
            group.push_back(label(L"", 650, y + 4, 46, 20, id + 1));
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
        label(L"Edge compensation (px):", 24, 86, 170);
        HWND edge = edit(200, 82, 100, ID_EDGE, ES_NUMBER);
        HWND edgeSpin = child(UPDOWN_CLASSW, nullptr, UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS | UDS_NOTHOUSANDS,
                              0, 0, 0, 0, ID_EDGESPIN);
        SendMessageW(edgeSpin, UDM_SETBUDDY, (WPARAM)edge, 0);
        SendMessageW(edgeSpin, UDM_SETRANGE32, 0, 32);
        SetWindowTheme(edgeSpin, L"DarkMode_Explorer", nullptr);
        heading(L"BEHAVIOR", 24, 126);
        checkbox(L"Stay off while audio is playing", 24, 154, 330, ID_MEDIA);
        checkbox(L"Stay off while an app keeps the display awake", 24, 182, 330, ID_WAKE);
        checkbox(L"Stay off during fullscreen apps", 24, 210, 330, ID_FULLSCREEN);
        checkbox(L"Independent idle timer for each monitor", 24, 238, 330, ID_PERMON);
        checkbox(L"Detect audio per monitor", 24, 266, 330, ID_PERAUDIO);
        checkbox(L"Check for updates automatically", 24, 294, 330, ID_AUTOUPDATE);
        checkbox(L"Debug mode", 24, 322, 330, ID_DEBUG);
        checkbox(L"Start PixelWard with Windows", 24, 350, 330, ID_STARTUP);
        heading(L"MONITORS", 24, 394);
        std::vector<Mon> monitors = Monitors();
        int y = 422;
        for (size_t i = 0; i < monitors.size(); ++i, y += 30) checkbox(monitors[i].label.c_str(), 24, y, 330, ID_MONITOR + (int)i);
        leftColumnEnd = y + 20;
        int bottom = 620;

        // Right column: options for the selected style share one area
        heading(L"SCREEN SAVER", 384, 20);
        for (int i = 0; i < 4; ++i) push(STYLES[i], 384 + i * 80, 46, 74, 34, ID_STYLE0 + i);
        slider(grpBright, L"Brightness:", 98, ID_BRIGHT, 1, 100);
        grpCustom.push_back(label(L"Image / GIF:", 384, 136, 90));
        grpCustom.push_back(edit(476, 132, 138, ID_PATH));
        grpCustom.push_back(push(L"Browse...", 620, 132, 76, 26, ID_BROWSE));
        grpCustom.push_back(checkbox(L"Fill the screen (crop to fit)", 384, 166, 312, ID_FILL));
        grpCustom.push_back(checkbox(L"Slowly drift the image (burn-in protection)", 384, 194, 312, ID_DRIFT));
        slider(grpCustom, L"Drift speed:", 222, ID_SPEED, 1, 100);
        slider(grpStars, L"Star count:", 132, ID_STARS, 20, 600);
        slider(grpStars, L"Star speed:", 166, ID_STARSPD, 10, 200);
        grpClock.push_back(checkbox(L"24-hour clock", 384, 132, 150, ID_CLOCK24));
        grpClock.push_back(checkbox(L"Show seconds", 540, 132, 156, ID_CLOCKSEC));
        grpClock.push_back(checkbox(L"Show date", 384, 160, 150, ID_CDATE));
        grpClock.push_back(checkbox(L"Move around", 540, 160, 156, ID_CMOVE));
        slider(grpClock, L"Size:", 190, ID_CSIZE, 40, 250);
        slider(grpClock, L"Move speed:", 220, ID_CSPEED, 1, 100);
        auto combo = [&](int x, int cy, int w, int id) {
            HWND box = child(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, x, cy, w, 200, id);
            SetWindowTheme(box, L"DarkMode_CFD", nullptr);
            grpClock.push_back(box);
            return box;
        };
        HWND fontBox = combo(384, 250, 150, ID_CFONT);
        for (const wchar_t* f : {L"Segoe UI", L"Segoe UI Light", L"Bahnschrift", L"Cascadia Mono", L"Consolas", L"Arial",
                                 L"Georgia", L"Times New Roman", L"Courier New"})
            SendMessageW(fontBox, CB_ADDSTRING, 0, (LPARAM)f);
        HWND colorBox = combo(540, 250, 156, ID_CCOLOR);
        for (const wchar_t* n : {L"Soft blue-gray", L"White", L"Blue", L"Green", L"Amber", L"Red", L"Purple"})
            SendMessageW(colorBox, CB_ADDSTRING, 0, (LPARAM)n);
        std::vector<HWND> always;
        slider(always, L"Fade in:", FLOW_BASE, ID_FADE, 0, 10);
        for (HWND h : always) flow.push_back({h, FLOW_BASE + (h == always[1] ? 0 : 4)});
        flow.push_back({label(L"Toggle hotkey:", 384, 330, 100), 330});
        flow.push_back({edit(490, 326, 100, ID_HOTKEY), 326});
        flow.push_back({label(L"e.g. Ctrl+Alt+O", 598, 330, 100, 20, ID_GRAY), 330});
        heading(L"LIVE PREVIEW", 384, 364);
        flow.push_back({headings.back(), 364});
        flow.push_back({child(L"PixelWardPreview", L"", 0, 384, 390, 312, 110, ID_PREVIEW), 390});
        flow.push_back({label(L"", 384, 506, 312, 38, ID_RISK), 506});
        flow.push_back({label(L"Use at your own risk: burn-in scores are estimates, not guarantees. The authors accept no responsibility "
                              L"for panel damage.", 384, 550, 312, 44, ID_GRAY), 550});

        // Bottom row (moved by Relayout)
        footer.push_back({push(L"Apply", 24, bottom, 84, 36, ID_APPLY), 0});
        footer.push_back({push(L"Preview", 116, bottom, 84, 36, ID_PREVIEWBTN), 0});
        footer.push_back({push(L"Open config file", 208, bottom, 124, 36, ID_OPENCFG), 0});
        footer.push_back({push(L"Check for updates", 340, bottom, 150, 36, ID_UPDATES), 0});
        footer.push_back({push(L"Close", 622, bottom, 74, 36, ID_CLOSE), 0});
        wchar_t versionText[40];
        swprintf_s(versionText, L"Version %S", PIXELWARD_VERSION);
        footer.push_back({label(versionText, 500, bottom + 10, 116, 20, ID_GRAY), 10});

        EnumChildWindows(hwnd, [](HWND c, LPARAM) -> BOOL {
            SendMessageW(c, WM_SETFONT, (WPARAM)uiFont, TRUE);
            int id = GetDlgCtrlID(c);
            if (IsCheck(id) || (id >= ID_STYLE0 && id < ID_STYLE0 + 4)) SetWindowSubclass(c, AccessibleButtonProc, 1, 0);
            return TRUE;
        }, 0);
        for (HWND h : headings) SendMessageW(h, WM_SETFONT, (WPARAM)boldFont, TRUE);
        RECT rc = {0, 0, S(720), S(bottom + 60)};
        AdjustWindowRectExForDpi(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, 0, dpi);
        SetWindowPos(hwnd, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        FillControls();
        return 0;
    }
    case WM_CTLCOLORLISTBOX:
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
        {
            int id = GetDlgCtrlID((HWND)lp);
            if (id >= ID_BRIGHT && id <= ID_CCOLOR && SendMessageW((HWND)lp, TBM_GETRANGEMAX, 0, 0) > 0) {
                SetDlgItemTextW(hwnd, id + 1, (std::to_wstring(SliderPos(id)) + Suffix(id)).c_str());
                if (id == ID_BRIGHT) SetTimer(hwnd, 1, 200, nullptr);
            }
        }
        UpdateApply();
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        bool check = IsCheck(id);
        if (id == IDCANCEL) { ShowWindow(hwnd, SW_HIDE); return 0; }   // Esc
        if (id == ID_PATH && code == EN_CHANGE) SetTimer(hwnd, 1, 400, nullptr);
        else if (id >= ID_STYLE0 && id < ID_STYLE0 + 4 && code == BN_CLICKED) {
            curStyle = id - ID_STYLE0;
            for (int i = 0; i < 4; ++i) {
                InvalidateRect(GetDlgItem(hwnd, ID_STYLE0 + i), nullptr, FALSE);
                NotifyWinEvent(EVENT_OBJECT_STATECHANGE, GetDlgItem(hwnd, ID_STYLE0 + i), OBJID_CLIENT, CHILDID_SELF);
            }
            ShowGroups();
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
                ShowGroups();
                UpdateRisk();
            }
        } else if (id == ID_APPLY && code == BN_CLICKED) ApplySettings();
        else if (id == ID_OPENCFG && code == BN_CLICKED) {
            SaveConfig(g);
            ShellExecuteW(hwnd, L"open", IniPath().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (id == ID_UPDATES && code == BN_CLICKED) CheckForUpdates();
        else if (id == ID_PREVIEWBTN && code == BN_CLICKED) { Cfg c; if (ReadControls(c, true)) StartSaver(true, c); }
        else if (id == ID_CLOSE && code == BN_CLICKED) ShowWindow(hwnd, SW_HIDE);
        UpdateApply();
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
        else { g.style = style; SaveConfig(g); if (hSettings) FillControls(); }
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
        WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION);
        return 0;
    case WM_WTSSESSION_CHANGE: {
        int effect = SessionEffect(wp);
        if (effect > 0) { sessionBlocked = true; StopSaver(); }
        else if (effect < 0) { sessionBlocked = false; ResetActivity(); }
        Log("session event %d", (int)wp);
        return 0;
    }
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
        if (wp == PBT_APMSUSPEND || wp == PBT_APMRESUMEAUTOMATIC) { StopSaver(); ResetActivity(); }   // never show a stale saver after sleep
        return TRUE;
    case WM_DESTROY:
        WTSUnRegisterSessionNotification(hwnd);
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
    check(!ParseVersion("1.0.0/other", a) && !ParseVersion("1.0", a) && !ParseVersion("1.0.0.1", a) && !ParseVersion("01.0.0", a) &&
          !ParseVersion("1.65536.0", a) && !ParseVersion("-1.0.0", a) && !ParseVersion("", a), "version rejects malformed input");
    check(ParseVersion("1.9.99", a) && ParseVersion("1.10.0", b) && std::lexicographical_compare(a, a + 3, b, b + 3), "version compares numerically");
    std::string mv, ms;
    const std::string hex = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    check(ParseManifest("1.10.0 " + hex + "\r\n", "1.0.0", &mv, &ms) == 4 && mv == "1.10.0" && ms == hex, "manifest: newer version available");
    check(ParseManifest("1.0.0 " + hex, "1.0.0", &mv, &ms) == 3, "manifest: same version is current");
    check(ParseManifest("0.9.0 " + hex, "1.0.0", &mv, &ms) == 3, "manifest: older version is current");
    check(ParseManifest("v1.3.0 " + hex, "1.0.0", &mv, &ms) == 5 && ParseManifest("1.3.0 abc", "1.0.0", &mv, &ms) == 5 &&
          ParseManifest("1.3.0", "1.0.0", &mv, &ms) == 5 && ParseManifest("1.3.0/x " + hex, "1.0.0", &mv, &ms) == 5, "manifest rejects malformed lines");
    check(ParseManifest("1.3.0 " + std::string(64, 'G'), "1.0.0", &mv, &ms) == 5, "manifest rejects non-hex checksum");
    Cfg c;
    c.idle = 77; c.style = 2; c.brightness = 33; c.driftSpeed = 55; c.starCount = 250; c.clock24 = false; c.fade = 3; c.edge = 4; c.wake = false; c.fill = true; c.clockFont = L"Consolas"; c.clockColor = 3; c.clockDate = true; c.clockMove = false; c.clockSpeed = 44; c.drift = false; c.image = L"C:\\x ; y\\\x661f.png"; c.hotkey = L"Ctrl+Shift+F9"; c.perMonitor = true; c.perMonitorMedia = true; c.skipFullscreen = false; c.autoUpdate = false;
    std::vector<Mon> monitors = Monitors();
    check(!monitors.empty(), "monitors found");
    if (!monitors.empty()) c.off.push_back(monitors[0].name);
    check(SaveConfig(c), "config saves");
    Cfg loaded;
    LoadConfig(loaded);
    check(loaded.idle == 77 && loaded.driftSpeed == 55 && loaded.starCount == 250 && !loaded.clock24 && loaded.fade == 3 && loaded.edge == 4 &&
          !loaded.wake && loaded.fill && loaded.clockFont == L"Consolas" && loaded.clockColor == 3 && loaded.clockDate &&
          !loaded.clockMove && loaded.clockSpeed == 44 && loaded.style == 2 && loaded.brightness == 33 && !loaded.drift && loaded.image == c.image &&
          loaded.hotkey == c.hotkey && loaded.off == c.off &&
          loaded.perMonitor && loaded.perMonitorMedia && !loaded.skipFullscreen && !loaded.autoUpdate, "config round trip");
    for (int white = 1; white >= 0; --white) {
        Bitmap bitmap(50, 50, PixelFormat32bppARGB);
        { Graphics gr(&bitmap); gr.Clear(white ? Color(255, 255, 255, 255) : Color(255, 0, 0, 0)); }
        std::wstring text = Estimate(bitmap, 100, false, {});
        check(text.find(white ? L"High" : L"Low") != std::wstring::npos, white ? "white image scores High" : "black image scores Low");
    }
    // Per-monitor logic
    {
        Cfg k;
        k.perMonitor = true; k.perMonitorMedia = true; k.media = true; k.wake = true;
        Blockers none;
        check(!IsBlocked(k, none, L"A"), "nothing blocks an idle monitor");
        Blockers playing; playing.media.playing = true; playing.media.devices = {L"A"};
        check(IsBlocked(k, playing, L"A") && !IsBlocked(k, playing, L"B"), "audio on one monitor blocks only that monitor");
        playing.media.unattributed = true;
        check(IsBlocked(k, playing, L"B"), "audio from an unknown window blocks every monitor");
        k.perMonitorMedia = false;
        Blockers other; other.media.playing = true; other.media.devices = {L"A"};
        check(IsBlocked(k, other, L"B"), "without per-monitor audio any audio blocks every monitor");
        k.perMonitorMedia = true;
        k.perMonitor = false;
        check(IsBlocked(k, other, L"B"), "global mode: any audio blocks every monitor");
        k.perMonitor = true;
        Blockers awake; awake.wake = true; awake.foreground = L"A";
        check(IsBlocked(k, awake, L"A") && !IsBlocked(k, awake, L"B"), "display request blocks the focused monitor only");
        Blockers full; full.fullscreen.devices = {L"B"};
        check(IsBlocked(k, full, L"B") && !IsBlocked(k, full, L"A"), "fullscreen app blocks its monitor only");
        full.fullscreen.all = true;
        check(IsBlocked(k, full, L"A"), "fullscreen game or presentation blocks everything");
        Blockers locked; locked.all = true;
        check(IsBlocked(k, locked, L"A"), "locked or remote session blocks everything");
        check(AttributeInput(true, true, L"A", L"B") == std::vector<std::wstring>{L"A"}, "mouse use counts for the cursor monitor");
        check(AttributeInput(false, true, L"A", L"B") == (std::vector<std::wstring>{L"A", L"B"}), "typing counts for cursor and focus monitors");
        check(AttributeInput(false, true, L"A", L"A") == std::vector<std::wstring>{L"A"} && AttributeInput(false, false, L"A", L"B").empty(),
              "no duplicate or phantom input");
        check(SessionEffect(WTS_SESSION_LOCK) == 1 && SessionEffect(WTS_REMOTE_DISCONNECT) == 1 && SessionEffect(WTS_SESSION_UNLOCK) == -1 &&
              SessionEffect(WTS_CONSOLE_CONNECT) == -1 && SessionEffect(99) == 0, "session lock and unlock events");
        RECT screen = {0, 0, 1920, 1080};
        check(WindowCoversMonitor({0, 0, 1920, 1080}, screen) && WindowCoversMonitor({-1, -1, 1921, 1081}, screen) &&
              !WindowCoversMonitor({0, 0, 1920, 1040}, screen), "fullscreen window detection");
        MediaInfo media = Media();
        FullscreenInfo fullscreenNow = FullscreenState();
        check(media.playing || media.devices.empty(), "audio detection runs");
        (void)fullscreenNow;
    }
    g = c;
    g.perMonitor = false;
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
    ShowSettings();
    check(hSettings != nullptr, "settings window opens");
    if (hSettings) {
        int heights[4];
        bool tidy = true;
        for (int style = 0; style < 4; ++style) {
            curStyle = style;
            ShowGroups();
            RECT win, cl, last = {};
            GetWindowRect(hSettings, &win);
            heights[style] = win.bottom - win.top;
            GetClientRect(hSettings, &cl);
            // Nothing may overlap the bottom row, and the bottom row must leave only a small margin.
            HWND apply = GetDlgItem(hSettings, ID_APPLY), risk = GetDlgItem(hSettings, ID_RISK), gray = nullptr;
            RECT a, r;
            GetWindowRect(apply, &a);
            GetWindowRect(risk, &r);
            POINT pa = {a.left, a.top}, pr = {r.left, r.bottom};
            ScreenToClient(hSettings, &pa);
            ScreenToClient(hSettings, &pr);
            tidy = tidy && pr.y <= pa.y && cl.bottom - (pa.y + (a.bottom - a.top)) <= S(70);
            (void)last; (void)gray;
        }
        check(tidy, "settings layout has no overlap or dead space at the bottom");
        {
            IAccessible* acc = nullptr;
            VARIANT self;
            self.vt = VT_I4;
            self.lVal = CHILDID_SELF;
            VARIANT role = {}, state = {};
            BSTR name = nullptr;
            SetCheck(ID_MEDIA, true);
            bool got = SUCCEEDED(AccessibleObjectFromWindow(GetDlgItem(hSettings, ID_MEDIA), OBJID_CLIENT, IID_PPV_ARGS(&acc))) && acc;
            check(got, "checkbox exposes an accessible object");
            if (got) {
                check(SUCCEEDED(acc->get_accRole(self, &role)) && role.lVal == ROLE_SYSTEM_CHECKBUTTON, "checkbox reports the check box role");
                check(SUCCEEDED(acc->get_accName(self, &name)) && name && !wcscmp(name, L"Stay off while audio is playing"), "checkbox has an accessible name");
                SysFreeString(name);
                check(SUCCEEDED(acc->get_accState(self, &state)) && (state.lVal & STATE_SYSTEM_CHECKED), "checked checkbox reports checked");
                SetCheck(ID_MEDIA, false);
                check(SUCCEEDED(acc->get_accState(self, &state)) && !(state.lVal & STATE_SYSTEM_CHECKED), "unchecked checkbox reports not checked");
                acc->Release();
            }
            IAccessible* radio = nullptr;
            if (SUCCEEDED(AccessibleObjectFromWindow(GetDlgItem(hSettings, ID_STYLE0 + 1), OBJID_CLIENT, IID_PPV_ARGS(&radio))) && radio) {
                curStyle = 1;
                check(SUCCEEDED(radio->get_accRole(self, &role)) && role.lVal == ROLE_SYSTEM_RADIOBUTTON &&
                      SUCCEEDED(radio->get_accState(self, &state)) && (state.lVal & STATE_SYSTEM_CHECKED), "style buttons are radio buttons with state");
                radio->Release();
            } else check(false, "style buttons are radio buttons with state");
            SetCheck(ID_MEDIA, true);
        }
        SetCheck(ID_PERMON, false);
        UpdateApply();
        bool offWhenUnticked = !IsWindowEnabled(GetDlgItem(hSettings, ID_PERAUDIO));
        SetCheck(ID_PERMON, true);
        UpdateApply();
        check(offWhenUnticked && IsWindowEnabled(GetDlgItem(hSettings, ID_PERAUDIO)), "per-monitor audio is greyed out unless per-monitor idle is on");
        check(heights[1] < heights[2] && heights[0] <= heights[1], "settings window shrinks for styles with fewer options");
        ShowWindow(hSettings, SW_HIDE);
    }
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
    bool isolated = GetEnvironmentVariableW(L"PIXELWARD_HOME", nullptr, 0) > 0;   // tests run beside a real instance
    if (!selftest && !isolated && GetLastError() == ERROR_ALREADY_EXISTS) {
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
    ApplyPalette();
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
