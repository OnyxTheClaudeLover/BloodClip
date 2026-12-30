// Hidden message window: global hotkeys, tray icon, toasts, power/display events, statistics.
#include "core.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>

enum { HK_SAVE = 1, HK_PAUSE, HK_MIC, HK_SHOW, HK_VOICE, HK_N };
static const char *HK_KEY[] = {"", "hk_save", "hk_pause", "hk_mic", "hk_show", "hk_voice"};
static const char *HK_EV[] = {"", "save", "toggle_pause", "toggle_mic", "toggle_show", "toggle_voice"};
enum { WM_TRAY = WM_APP + 1, WM_REHOTKEY, WM_UNUSED, WM_SHOWME, WM_CAPKEY, T_STATS = 1, T_CAP };
enum { M_OPEN = 100, M_SAVE, M_PAUSE, M_MIC, M_SETTINGS, M_EXIT, M_VOICE, M_FOLDER };
extern HINSTANCE g_inst;

static HWND wnd; static UINT taskbar_msg;
static std::mutex cap_mu; static std::string cap_res; static bool capturing;

// ---------------------------------------------------------------- hotkeys
static void register_all() {
    int err = 0; Config c = cfg_copy();
    for (int i = 1; i < HK_N; i++) {
        UnregisterHotKey(wnd, i); int v = c.i(HK_KEY[i]);
        if (!v || capturing) continue;
        if (!RegisterHotKey(wnd, i, (v >> 8 & 15) | MOD_NOREPEAT, v & 255)) { err |= 1 << i; logf("hotkey %s unavailable (%lu)", HK_KEY[i], GetLastError()); }
    }
    G.hk_err = err;
}
void begin_hotkey_capture() { PostMessageW(wnd, WM_CAPKEY, 0, 0); }
std::string take_hotkey_capture() { std::lock_guard<std::mutex> l(cap_mu); std::string r = cap_res; cap_res.clear(); return r; }
static bool down(int v) { return GetAsyncKeyState(v) & 0x8000; }
// Runs only while the user is recording a binding.
static void poll_capture() {
    static int ticks; static bool armed; if (!armed) { armed = true; ticks = 0; }
    int mods = (down(VK_MENU) ? MOD_ALT : 0) | (down(VK_CONTROL) ? MOD_CONTROL : 0) | (down(VK_SHIFT) ? MOD_SHIFT : 0) | (down(VK_LWIN) || down(VK_RWIN) ? MOD_WIN : 0);
    std::string r;
    if (++ticks > 600) r = "cancel";
    for (int v = 8; v < 255 && r.empty() && ticks > 8; v++) {
        if ((v >= VK_SHIFT && v <= VK_MENU) || v == VK_LWIN || v == VK_RWIN || (v >= VK_LSHIFT && v <= VK_RMENU) || v == VK_CAPITAL || !down(v)) continue;
        if (v == VK_ESCAPE && !mods) r = "cancel"; else r = fmt("%d", mods << 8 | v);
    }
    if (r.empty()) return;
    KillTimer(wnd, T_CAP); armed = false; capturing = false;
    { std::lock_guard<std::mutex> l(cap_mu); cap_res = r; }
    SetTimer(wnd, T_CAP + 10, 400, 0); // re-register once the pressed key has been released
}

// ---------------------------------------------------------------- tray
static NOTIFYICONDATAW nid;
static void tray(DWORD op) {
    int s = G.status; const char *t = s == ST_RECORDING ? "BloodClip - recording" : s == ST_PAUSED ? "BloodClip - paused" : s == ST_UNAVAILABLE ? "BloodClip - waiting for source" : s == ST_ERROR ? "BloodClip - recording error" : "BloodClip";
    nid.cbSize = sizeof nid; nid.hWnd = wnd; nid.uID = 1; nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP; nid.uCallbackMessage = WM_TRAY;
    if (!nid.hIcon) nid.hIcon = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wcscpy(nid.szTip, wide(t).c_str()); Shell_NotifyIconW(op, &nid);
}
static void show_main(bool force) {
    HWND h = G.main_hwnd; if (!h) return;
    if (!force && IsWindowVisible(h) && !IsIconic(h) && GetForegroundWindow() == h) { ShowWindow(h, SW_HIDE); return; }
    ShowWindow(h, IsIconic(h) ? SW_RESTORE : SW_SHOW); SetForegroundWindow(h); push_event("shown");
}
static std::wstring key_text(int v) { // "Ctrl+Shift+F8" for the menu's shortcut column
    if (!v) return L""; std::wstring o; if (v >> 8 & MOD_CONTROL) o += L"Ctrl+"; if (v >> 8 & MOD_SHIFT) o += L"Shift+"; if (v >> 8 & MOD_ALT) o += L"Alt+"; if (v >> 8 & MOD_WIN) o += L"Win+";
    UINT sc = MapVirtualKeyW(v & 255, MAPVK_VK_TO_VSC); wchar_t b[64] = L""; bool ext = (v & 255) >= VK_PRIOR && (v & 255) <= VK_DELETE; GetKeyNameTextW(sc << 16 | (ext ? 1 << 24 : 0), b, 64); return o + b;
}
static void menu() {
    // Follow the Windows dark or light setting; without it Win32 menus are always light.
    static bool dark = [] { HMODULE u = LoadLibraryExW(L"uxtheme.dll", 0, LOAD_LIBRARY_SEARCH_SYSTEM32); OSVERSIONINFOEXW v{}; v.dwOSVersionInfoSize = sizeof v; v.dwBuildNumber = 18362; if (u && VerifyVersionInfoW(&v, VER_BUILDNUMBER, VerSetConditionMask(0, VER_BUILDNUMBER, VER_GREATER_EQUAL))) if (auto f = (int(WINAPI *)(int))(void *)GetProcAddress(u, MAKEINTRESOURCEA(135))) f(1); return true; }(); (void)dark;
    Config c = cfg_copy(); HMENU m = CreatePopupMenu(); bool rec = c.i("recording", 1); int s = G.status, held = 0; { std::lock_guard<std::mutex> l(G.mu); held = (int)(G.ring.span() / TPS); }
    std::wstring head = s == ST_RECORDING ? wide(fmt("Recording, %d of %d seconds held", std::min(held, c.i("seconds", 60)), c.i("seconds", 60))) : s == ST_PAUSED ? L"Paused" : s == ST_UNAVAILABLE ? L"Waiting for the capture source" : s == ST_ERROR ? L"Recording stopped by an error" : L"Starting";
    auto add = [&](UINT f, UINT id, std::wstring t, const char *hk) { std::wstring k = hk ? key_text(c.i(hk)) : L""; AppendMenuW(m, MF_STRING | f, id, (t + (k.empty() ? L"" : L"\t" + k)).c_str()); };
    AppendMenuW(m, MF_STRING | MF_GRAYED, 0, head.c_str()); AppendMenuW(m, MF_SEPARATOR, 0, 0); add(0, M_OPEN, L"Open BloodClip", "hk_show"); add(rec ? 0 : MF_GRAYED, M_SAVE, L"Save clip", "hk_save"); add(0, M_FOLDER, L"Open clip folder", 0); AppendMenuW(m, MF_SEPARATOR, 0, 0);
    add(0, M_PAUSE, rec ? L"Pause recording" : L"Resume recording", "hk_pause"); add(c.i("mic") ? MF_CHECKED : 0, M_MIC, L"Record microphone", "hk_mic"); add(c.i("voice") ? MF_CHECKED : 0, M_VOICE, L"Voice clipping", "hk_voice"); AppendMenuW(m, MF_SEPARATOR, 0, 0);
    add(0, M_SETTINGS, L"Settings", 0); add(0, M_EXIT, L"Quit BloodClip", 0); SetMenuDefaultItem(m, M_OPEN, FALSE);
    POINT p; GetCursorPos(&p); SetForegroundWindow(wnd); TrackPopupMenu(m, TPM_RIGHTBUTTON, p.x, p.y, 0, wnd, 0); PostMessageW(wnd, WM_NULL, 0, 0); DestroyMenu(m);
}
static void act(const char *e) { if (!strcmp(e, "save")) request_save("hotkey"); else if (!strcmp(e, "toggle_show")) show_main(false); else push_event(std::string("action\t") + e); }

// ---------------------------------------------------------------- statistics
// Free space on the clip drive. The test harness can substitute a value so no real drive is filled.
ULONGLONG free_bytes(const Config &c, ULONGLONG real) { return G.test && !c.s("test_free_mb").empty() ? (ULONGLONG)c.i("test_free_mb") << 20 : real; }
static void system_prefs() {
    BOOL an = TRUE; SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &an, 0); G.sys_calm = !an;
    HIGHCONTRASTW hc{}; hc.cbSize = sizeof hc; G.sys_hc = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
    DWORD v = 0, n = 4; if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, 0, &v, &n)) v = 0; G.sys_light = v != 0;
}
static void stats() {
    static ULONGLONG lc, lw; FILETIME a, b, k, u; GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u);
    auto q = [](FILETIME f) { return (ULONGLONG)f.dwHighDateTime << 32 | f.dwLowDateTime; }; ULONGLONG c = q(k) + q(u), w = now100();
    static int cores = [] { SYSTEM_INFO s; GetSystemInfo(&s); return (int)s.dwNumberOfProcessors; }();
    if (lw && w > lw) G.cpu10 = (int)((c - lc) * 1000 / (w - lw) / cores); lc = c; lw = w;
    PROCESS_MEMORY_COUNTERS_EX pm{}; pm.cb = sizeof pm; GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pm, sizeof pm); G.ram_mb = (int)(pm.WorkingSetSize >> 20);
    MEMORYSTATUSEX ms; ms.dwLength = sizeof ms; GlobalMemoryStatusEx(&ms); G.sys_ram_mb = (int)(ms.ullTotalPhys >> 20);
    static PDH_HQUERY pq; static PDH_HCOUNTER pc; static bool tried;
    if (!tried) { tried = true; std::wstring p = L"\\GPU Engine(pid_" + std::to_wstring(GetCurrentProcessId()) + L"_*)\\Utilization Percentage"; if (PdhOpenQueryW(0, 0, &pq) || PdhAddEnglishCounterW(pq, p.c_str(), 0, &pc)) pc = 0; }
    static int slow; if (pc && slow++ % 2 == 0 && PdhCollectQueryData(pq) == 0) {
        DWORD n = 0, cnt = 0; PdhGetFormattedCounterArrayW(pc, PDH_FMT_DOUBLE, &n, &cnt, 0); std::vector<uint8_t> bf(n + 8);
        if (n && PdhGetFormattedCounterArrayW(pc, PDH_FMT_DOUBLE, &n, &cnt, (PDH_FMT_COUNTERVALUE_ITEM_W *)bf.data()) == 0) { double mx = 0; auto *it = (PDH_FMT_COUNTERVALUE_ITEM_W *)bf.data(); for (DWORD i = 0; i < cnt; i++) if (it[i].FmtValue.CStatus == 0) mx = std::max(mx, it[i].FmtValue.doubleValue); G.gpu10 = (int)(mx * 10); }
    }
    static int ls = -1, told; static bool last_stop; int s = G.status;
    if (s != ls) {
        tray(NIM_MODIFY); std::string m; { std::lock_guard<std::mutex> l(G.mu); m = G.message; }
        if (s == ST_RECORDING && last_stop) { toast("info", "Recording started"); play_sound("started"); } else if (s == ST_PAUSED && ls > 0) { toast("info", "Recording paused"); play_sound("paused"); }
        else if (s == ST_UNAVAILABLE && ls == ST_RECORDING) toast("warn", "Capture source lost"); else if (s == ST_ERROR) toast("error", "Recording stopped");
        if (s == ST_PAUSED || s == ST_ERROR || s == ST_UNAVAILABLE) last_stop = true; else if (s == ST_RECORDING) last_stop = false;
        ls = s;
    }
    Config cf = cfg_copy(); ULARGE_INTEGER fr;
    if (GetDiskFreeSpaceExW(wide(cf.s("dir")).c_str(), &fr, 0, 0)) { ULONGLONG left = free_bytes(cf, fr.QuadPart); bool low = left < (ULONGLONG)cf.i("low_disk_mb", 5120) << 20; if (low && !told) toast("warn", fmt("Storage low \xC2\xB7 %.1f GB left", left / 1073741824.0)); told = low; }
    system_prefs();
}

std::string foreground_game() {
    { Config c = cfg_copy(); if (c.s("source").compare(0, 7, "window:") == 0) { std::lock_guard<std::mutex> l(G.mu); return G.source_name; } }
    HWND h = GetForegroundWindow(); DWORD pid = 0; if (h) GetWindowThreadProcessId(h, &pid);
    wchar_t cls[64] = L""; if (h) GetClassNameW(h, cls, 64);
    if (!h || pid == GetCurrentProcessId() || !wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd")) return "Desktop";
    wchar_t t[128]; GetWindowTextW(h, t, 128); return utf8(t);
}

// ---------------------------------------------------------------- main window hooks
static LRESULT CALLBACK main_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (m == WM_CLOSE && !G.quit && cfg_copy().i("close_to_tray", 1)) { ShowWindow(h, SW_HIDE); push_event("hidden"); return 0; }
    if (m == WM_SYSCOMMAND && (w & 0xFFF0) == SC_MINIMIZE && cfg_copy().i("min_to_tray")) { ShowWindow(h, SW_HIDE); push_event("hidden"); return 0; }
    if (m == WM_NCDESTROY) { G.main_hwnd = nullptr; RemoveWindowSubclass(h, main_proc, 1); }
    return DefSubclassProc(h, m, w, l);
}
void attach_main(const std::string &title) { // called on the UI thread
    HWND h = 0; std::wstring t = wide(title);
    while ((h = FindWindowExW(0, h, 0, t.c_str()))) { DWORD p; GetWindowThreadProcessId(h, &p); if (p == GetCurrentProcessId()) break; }
    if (!h) { logf("main window not found"); return; }
    G.main_hwnd = h; SetWindowSubclass(h, main_proc, 1, 0);
    for (int big = 0; big < 2; big++) if (HANDLE ic = LoadImageW(g_inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(big ? SM_CXICON : SM_CXSMICON), GetSystemMetrics(big ? SM_CYICON : SM_CYSMICON), 0)) SendMessageW(h, WM_SETICON, big, (LPARAM)ic);
}
std::string placement() {
    HWND h = G.main_hwnd; WINDOWPLACEMENT p; p.length = sizeof p; if (!h || !GetWindowPlacement(h, &p)) return "";
    return fmt("%ld,%ld,%ld,%ld,%d", p.rcNormalPosition.left, p.rcNormalPosition.top, p.rcNormalPosition.right, p.rcNormalPosition.bottom, p.showCmd == SW_SHOWMAXIMIZED);
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == taskbar_msg && m) { tray(NIM_ADD); return 0; }
    switch (m) {
        case WM_HOTKEY: if (w > 0 && w < HK_N) { static ULONGLONG last[HK_N]; ULONGLONG n = GetTickCount64(); if (n - last[w] > 300) { last[w] = n; act(HK_EV[w]); } } return 0;
        case WM_REHOTKEY: register_all(); return 0;
        case WM_CAPKEY: capturing = true; register_all(); SetTimer(h, T_CAP, 15, 0); return 0;
        case WM_SHOWME: show_main(true); return 0;
        case WM_TIMER:
            if (w == T_STATS) stats(); else if (w == T_CAP) poll_capture(); else if (w == T_CAP + 10) { KillTimer(h, w); register_all(); }
            return 0;
        case WM_TRAY: if (LOWORD(l) == WM_LBUTTONUP) show_main(true); else if (LOWORD(l) == WM_RBUTTONUP) menu(); return 0;
        case WM_COMMAND:
            switch (LOWORD(w)) { case M_OPEN: show_main(true); break; case M_SAVE: request_save("tray"); break; case M_PAUSE: push_event("action\ttoggle_pause"); break; case M_MIC: push_event("action\ttoggle_mic"); break; case M_SETTINGS: show_main(true); push_event("action\tsettings"); break; case M_EXIT: push_event("action\tquit"); break; case M_VOICE: push_event("action\ttoggle_voice"); break; case M_FOLDER: ShellExecuteW(0, L"open", wide(cfg_copy().s("dir")).c_str(), 0, 0, SW_SHOWNORMAL); break; }
            return 0;
        case WM_DISPLAYCHANGE: G.recapture = true; return 0;
        case WM_POWERBROADCAST:
            if (w == PBT_APMSUSPEND) logf("system is going to sleep");
            // Devices may be gone after sleep and the buffered seconds belong to another moment: start clean.
            if (w == PBT_APMRESUMEAUTOMATIC) { logf("system resumed"); { std::lock_guard<std::mutex> g(G.mu); G.ring.clear(); } G.restart_video = G.restart_audio = G.restart_mic = G.restart_voice = true; register_all(); if (!Shell_NotifyIconW(NIM_MODIFY, &nid)) tray(NIM_ADD); }
            return TRUE;
        case WM_DESTROY: Shell_NotifyIconW(NIM_DELETE, &nid); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
void shell_thread(HANDLE ready) {
    CoInitializeEx(0, COINIT_APARTMENTTHREADED); 
    WNDCLASSW c{}; c.lpfnWndProc = proc; c.hInstance = g_inst; c.lpszClassName = L"BloodClipMsg"; RegisterClassW(&c);
    taskbar_msg = RegisterWindowMessageW(L"TaskbarCreated");
    wnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"BloodClipMsg", L"BloodClipMsg", WS_POPUP, 0, 0, 0, 0, 0, 0, g_inst, 0); G.msg_hwnd = wnd;
    system_prefs(); tray(NIM_ADD); SetTimer(wnd, T_STATS, 1000, 0); SetEvent(ready);
    MSG m; while (GetMessageW(&m, 0, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    CoUninitialize();
}
