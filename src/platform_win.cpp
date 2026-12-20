// platform_win.cpp - see platform.h
#include <winsock2.h>
#include <windows.h>
#include <commdlg.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <mmsystem.h>
#include <psapi.h>
#include <intrin.h>
#include <shellapi.h>
#include <shlobj.h>
#include "platform.h"
#include "sokol/sokol_app.h"
#include "sokol/sokol_gfx.h"

static void widen(wchar_t* out, int cap, const char* s) { if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, out, cap)) out[0] = 0; }
static void narrow(char* out, size_t cap, const wchar_t* w) {
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, nullptr, nullptr)) out[0] = 0;
    for (char* c = out; *c; c++) if (*c == '\\') *c = '/';
}
void platform_exe_dir(char* out, size_t cap) {
    wchar_t w[1024] = L"";
    GetModuleFileNameW(nullptr, w, 1023);
    narrow(out, cap, w);
    char* s = strrchr(out, '/');
    if (s) *s = 0;
}
static bool writable(const char* dir) {
    char t[1200];
    wchar_t w[1200];
    str_format(t, sizeof t, "%s/.spud-write-test", dir);
    widen(w, 1200, t);
    HANDLE f = CreateFileW(w, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    CloseHandle(f);
    return true;
}
void platform_data_dir(char* out, size_t cap) {
    platform_exe_dir(out, cap);
    if (writable(out)) return;
    wchar_t w[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, w))) {
        narrow(out, cap, w);
        size_t n = strlen(out);
        str_format(out + n, cap - n, "/Spudtuber");
        platform_make_dir(out);
    }
}
void platform_args(int argc, char** argv) {
    (void)argv;
    if (argc > 1 && AttachConsole(ATTACH_PARENT_PROCESS)) { // started from a console: say things there
        FILE* f;
        if (GetStdHandle(STD_ERROR_HANDLE) == nullptr || GetFileType(GetStdHandle(STD_ERROR_HANDLE)) == FILE_TYPE_UNKNOWN) f = freopen("CONOUT$", "w", stderr); else f = stderr;
        (void)f;
    }
}
bool platform_open_file(char* out, size_t cap, const char* title, const char* what, const char* const* exts) {
    wchar_t file[1024] = L"", filter[512], t[128];
    char f[512], list[256] = "";
    for (int i = 0; exts[i]; i++) { size_t n = strlen(list); str_format(list + n, sizeof list - n, "%s*.%s", i ? ";" : "", exts[i]); }
    str_format(f, sizeof f, "%s|%s|All files|*.*|", what, list);
    widen(filter, 512, f);
    for (wchar_t* c = filter; *c; c++) if (*c == L'|') *c = 0;
    widen(t, 128, title);
    wchar_t cwd[1024];
    GetCurrentDirectoryW(1024, cwd);
    OPENFILENAMEW o = {};
    o.lStructSize = sizeof o;
    o.hwndOwner = (HWND)sapp_win32_get_hwnd();
    o.lpstrFilter = filter;
    o.lpstrFile = file;
    o.nMaxFile = 1024;
    o.lpstrTitle = t;
    o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    bool ok = GetOpenFileNameW(&o) != 0;
    SetCurrentDirectoryW(cwd);
    if (ok) narrow(out, cap, file);
    return ok;
}
void platform_open_folder(const char* path) { wchar_t w[1200]; widen(w, 1200, path); for (wchar_t* c = w; *c; c++) if (*c == L'/') *c = L'\\'; ShellExecuteW(nullptr, L"open", w, nullptr, nullptr, SW_SHOWNORMAL); }
bool platform_is_dir(const char* path) { wchar_t w[1200]; widen(w, 1200, path); DWORD a = GetFileAttributesW(w); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
bool platform_make_dir(const char* path) { wchar_t w[1200]; widen(w, 1200, path); return CreateDirectoryW(w, nullptr) || GetLastError() == ERROR_ALREADY_EXISTS; }
int platform_list_dir(const char* path, void (*each)(const char*, bool, void*), void* user) {
    char p[1200], name[800];
    wchar_t w[1200];
    str_format(p, sizeof p, "%s/*", path);
    widen(w, 1200, p);
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileW(w, &d);
    int n = 0;
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (d.cFileName[0] == L'.') continue;
        narrow(name, sizeof name, d.cFileName);
        each(name, (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0, user);
        n++;
    } while (FindNextFileW(h, &d));
    FindClose(h);
    return n;
}
bool platform_copy_file(const char* from, const char* to) { wchar_t a[1200], b[1200]; widen(a, 1200, from); widen(b, 1200, to); return CopyFileW(a, b, FALSE) != 0; }

void platform_fit_window(int* w, int* h) {
    RECT r;
    HDC dc = GetDC(nullptr); // the manifest makes this the real scale of the main screen
    float scale = dc ? (float)GetDeviceCaps(dc, LOGPIXELSX) / 96.0f : 1;
    if (dc) ReleaseDC(nullptr, dc);
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0) || scale < 0.5f) return;
    int mw = (int)((float)(r.right - r.left) / scale) - 60, mh = (int)((float)(r.bottom - r.top) / scale) - 70; // frame and title bar
    if (*w > mw && mw > 400) *w = mw;
    if (*h > mh && mh > 300) *h = mh;
}
void platform_window_ready(void) {
    HWND w = (HWND)sapp_win32_get_hwnd();
    HICON big = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED);
    HICON small_ = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    if (big) SendMessageW(w, WM_SETICON, ICON_BIG, (LPARAM)big);
    if (small_) SendMessageW(w, WM_SETICON, ICON_SMALL, (LPARAM)small_);
}
void platform_set_on_top(bool on) { SetWindowPos((HWND)sapp_win32_get_hwnd(), on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); }
const char* platform_system_font(void) {
    static char found[300];
    static const char* const names[] = {"YuGothM.ttc", "meiryo.ttc", "msgothic.ttc", "malgun.ttf", "msyh.ttc"};
    char dir[260];
    if (!GetWindowsDirectoryA(dir, sizeof dir)) return nullptr;
    for (const char* n : names) { str_format(found, sizeof found, "%s\\Fonts\\%s", dir, n); if (file_exists(found)) return found; }
    return nullptr;
}
const char* platform_gpu_name(void) {
    static char name[200];
    if (*name) return name;
    ID3D11Device* dev = (ID3D11Device*)sg_d3d11_device();
    IDXGIDevice* dx = nullptr;
    IDXGIAdapter* ad = nullptr;
    str_copy(name, sizeof name, "unknown graphics");
    if (dev && SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dx)) && SUCCEEDED(dx->GetAdapter(&ad))) {
        DXGI_ADAPTER_DESC d;
        if (SUCCEEDED(ad->GetDesc(&d))) {
            char n[128];
            narrow(n, sizeof n, d.Description);
            D3D_FEATURE_LEVEL f = dev->GetFeatureLevel();
            str_format(name, sizeof name, "%s (D3D %d.%d)", n, f >> 12, (f >> 8) & 15);
        }
    }
    if (ad) ad->Release();
    if (dx) dx->Release();
    return name;
}
double platform_thread_ms(void) { // GetThreadTimes only counts in steps of 16 ms; cycles tick like the time stamp counter
    static ULONG64 tsc0;
    static double t0;
    ULONG64 c = 0, tsc = __rdtsc();
    if (!tsc0) { tsc0 = tsc; t0 = time_now(); return 0; }
    double ms = (time_now() - t0) * 1000;
    return QueryThreadCycleTime(GetCurrentThread(), &c) && ms > 1 ? (double)c / ((double)(tsc - tsc0) / ms) : 0;
}
float platform_cpu_percent(void) {
    static ULONGLONG c0;
    static double t0;
    FILETIME a, b, k, u;
    if (!GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u)) return 0;
    ULONGLONG c = ((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime);
    double t = time_now();
    float r = t0 > 0 && t > t0 ? (float)((double)(c - c0) * 1e-7 / (t - t0) * 100) : 0;
    c0 = c;
    t0 = t;
    return r;
}
size_t platform_memory(void) {
    PROCESS_MEMORY_COUNTERS_EX m = {};
    m.cb = sizeof m;
    return GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&m, sizeof m) ? m.PrivateUsage : 0;
}
void platform_steady(void) {
    timeBeginPeriod(1); // Sleep(1) that means it: the frame limiter depends on it
    // Windows 11 takes those exact timers away from a program whose window is covered or minimised, and both 10 and 11 may
    // run it on slow, thrifty cores. OBS still shows the avatar then, so say no to both. Windows 10 only knows the second.
    typedef BOOL (WINAPI *SetInfo)(HANDLE, int, void*, DWORD);
    struct { ULONG version, control, state; } no = {1, 1 | 4, 0}; // PROCESS_POWER_THROTTLING_EXECUTION_SPEED, _IGNORE_TIMER_RESOLUTION
    SetInfo set = (SetInfo)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation"); // Windows 8 on
    if (set && !set(GetCurrentProcess(), 4, &no, sizeof no)) { no.control = 1; set(GetCurrentProcess(), 4, &no, sizeof no); } // 4: ProcessPowerThrottling
    SetErrorMode(SEM_FAILCRITICALERRORS);
}
bool platform_in_front(void) { return GetForegroundWindow() == (HWND)sapp_win32_get_hwnd(); }
const char* platform_gpu_state(void) { // Windows 10 on
    static char s[120];
    static IDXGIAdapter3* adapter;
    ID3D11Device* dev = (ID3D11Device*)sg_d3d11_device();
    IDXGIDevice* dx = nullptr;
    IDXGIAdapter* ad = nullptr;
    if (!adapter && dev && SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dx)) && SUCCEEDED(dx->GetAdapter(&ad))) ad->QueryInterface(__uuidof(IDXGIAdapter3), (void**)&adapter);
    if (ad) ad->Release();
    if (dx) dx->Release();
    DXGI_QUERY_VIDEO_MEMORY_INFO i = {};
    if (!adapter || FAILED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &i))) return "unknown";
    str_format(s, sizeof s, "%d of %d MB", (int)(i.CurrentUsage >> 20), (int)(i.Budget >> 20));
    return s;
}
// The graphics chip has a queue of its own, and the processor's priority means nothing there: behind a game that keeps it busy
// a picture waits until everything the game has handed over is drawn. Only the real-time class goes first; "high" changes
// nothing. Neither needs an administrator. NVIDIA cards that do their own scheduling get "high", as in OBS: real-time can
// lock them up when their memory is full, and they share fairly by themselves.
static bool own_scheduling(const LUID& id) { // D3DKMT_WDDM_2_7_CAPS: Windows 10 2004 on
    struct { LUID id; UINT adapter; } open = {id, 0};
    UINT caps = 0;
    struct { UINT adapter; int type; void* data; UINT size; } ask = {0, 70, &caps, sizeof caps};
    typedef LONG (WINAPI *Call)(void*);
    HMODULE g = GetModuleHandleW(L"gdi32.dll");
    Call from_id = (Call)(void*)GetProcAddress(g, "D3DKMTOpenAdapterFromLuid"), query = (Call)(void*)GetProcAddress(g, "D3DKMTQueryAdapterInfo"), shut = (Call)(void*)GetProcAddress(g, "D3DKMTCloseAdapter");
    if (!from_id || !query || !shut || from_id(&open) != 0) return false;
    ask.adapter = open.adapter;
    bool on = query(&ask) == 0 && (caps & 2); // HwSchEnabled
    shut(&open.adapter);
    return on;
}
static void gpu_rank(int level) {
    static int done = -1;
    ID3D11Device* dev = (ID3D11Device*)sg_d3d11_device();
    IDXGIDevice* dx = nullptr;
    IDXGIAdapter* ad = nullptr;
    if (done == level || !dev || FAILED(dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dx))) return;
    done = level;
    DXGI_ADAPTER_DESC d = {};
    if (SUCCEEDED(dx->GetAdapter(&ad))) { ad->GetDesc(&d); ad->Release(); }
    const bool own = own_scheduling(d.AdapterLuid);
    typedef LONG (WINAPI *SetClass)(HANDLE, int);
    SetClass set = (SetClass)(void*)GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "D3DKMTSetProcessSchedulingPriorityClass"); // 2 normal ... 5 real-time
    const int want = level >= 2 ? (d.VendorId == 0x10DE && own ? 4 : 5) : level == 1 ? 3 : 2;
    LONG r = -1;
    int got = want;
    if (set) while ((r = set(GetCurrentProcess(), got)) != 0 && got > 2) got--;
    HRESULT h = dx->SetGPUThreadPriority(level >= 2 ? 7 : 0);
    dx->Release();
    log_line("graphics priority %d of 5%s%s%s", r == 0 ? got : 2, r == 0 && got == want ? "" : " (Windows refused more)", FAILED(h) ? ", not for the thread" : "", own ? ", the card schedules by itself" : "");
}
// High is not enough when the program in front runs at High too, or has threads at the very top: then every picture waits for
// its turn, seconds long with all cores busy. The multimedia scheduler (Vista on) ranks a thread above all of them without
// asking for an administrator, as it does for sound, for at most 80% of the time.
static volatile LONG g_level;
void platform_thread_rank(void) {
    static thread_local HANDLE task;
    typedef HANDLE (WINAPI *Join)(LPCWSTR, LPDWORD);
    typedef BOOL (WINAPI *Leave)(HANDLE);
    static const HMODULE lib = LoadLibraryExW(L"avrt.dll", nullptr, 0);
    static const Join join = lib ? (Join)(void*)GetProcAddress(lib, "AvSetMmThreadCharacteristicsW") : nullptr;
    static const Leave leave = lib ? (Leave)(void*)GetProcAddress(lib, "AvRevertMmThreadCharacteristics") : nullptr;
    const bool want = g_level >= 2;
    if (want == (task != nullptr) || !join || !leave) return;
    DWORD index = 0;
    if (!want) { leave(task); task = nullptr; }
    else if (!(task = join(L"Playback", &index))) { static bool told; if (!told) log_line("the multimedia scheduler refused: %lu", GetLastError()); told = true; }
}
void platform_set_priority(int level) {
    InterlockedExchange(&g_level, level);
    gpu_rank(level);
    platform_thread_rank();
    const DWORD want = level >= 2 ? HIGH_PRIORITY_CLASS : level == 1 ? ABOVE_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS;
    if (GetPriorityClass(GetCurrentProcess()) != want) SetPriorityClass(GetCurrentProcess(), want);
}

// Warudo is a Steam game: look in every Steam library for its data folder.
static bool try_library(const char* lib, char* out, size_t cap) {
    str_format(out, cap, "%s/steamapps/common/Warudo/Warudo_Data/StreamingAssets", lib);
    for (char* c = out; *c; c++) if (*c == '\\') *c = '/';
    return platform_is_dir(out);
}
bool platform_find_warudo(char* out, size_t cap) {
    if (const char* e = getenv("SPUDTUBER_WARUDO")) { str_copy(out, cap, e); return platform_is_dir(out); }
    char steam[600] = "";
    wchar_t w[600];
    DWORD n = sizeof w;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, w, &n) == ERROR_SUCCESS) narrow(steam, sizeof steam, w);
    else if (n = sizeof w, RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath", RRF_RT_REG_SZ, nullptr, w, &n) == ERROR_SUCCESS) narrow(steam, sizeof steam, w);
    if (!*steam) str_copy(steam, sizeof steam, "C:/Program Files (x86)/Steam");
    if (try_library(steam, out, cap)) return true;
    char vdf[700];
    str_format(vdf, sizeof vdf, "%s/steamapps/libraryfolders.vdf", steam);
    char* text = (char*)file_read(vdf, nullptr);
    bool found = false;
    for (char* p = text; p && !found && (p = strstr(p, "\"path\""));) { // "path"   "D:\\SteamLibrary"
        p = strchr(p + 6, '"');
        if (!p) break;
        char lib[600];
        size_t k = 0;
        for (p++; *p && *p != '"' && k + 1 < sizeof lib; p++) { if (*p == '\\' && p[1] == '\\') p++; lib[k++] = *p; }
        lib[k] = 0;
        found = try_library(lib, out, cap);
    }
    free(text);
    if (!found) out[0] = 0;
    return found;
}
