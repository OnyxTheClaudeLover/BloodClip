// Drives the real BloodClip.exe through Windows UI Automation, the interface Narrator and NVDA use, plus posted keys.
// Folder layout: ui_test.exe, app\ (the build under test), optional v1\ (older build for before/after numbers), setup\BloodClip-Setup.exe.
// Captures only its own pattern window. Results in out\report-ui.txt and out\*.png.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <initguid.h>
#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <uiautomationclient.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <algorithm>
#include <functional>
#include <set>
#include <string>
#include <thread>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#include "pattern.h"
typedef std::wstring W;
static W dir, app; static FILE *rep; static int passed, failed; static HWND win; static PROCESS_INFORMATION pi; static IUIAutomation *ua;
static std::string u8(const W &w) { int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), 0, 0, 0, 0); std::string s(n, 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, 0, 0); return s; }
static void check(bool ok, const char *n, const std::string &d = "") { (ok ? passed : failed)++; fprintf(rep, "%s  %s  %s\n", ok ? "PASS" : "FAIL", n, d.c_str()); fflush(rep); }
static void info(const std::string &d) { fprintf(rep, "info  %s\n", d.c_str()); fflush(rep); }
static bool wait_for(std::function<bool()> f, int ms) { for (int i = 0; i < ms / 50; i++) { if (f()) return true; Sleep(50); } return f(); }
static std::string slurp(const W &p) { std::string o; if (FILE *f = _wfopen(p.c_str(), L"rb")) { char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f))) o.append(b, n); fclose(f); } return o; }
static std::string log_() { return slurp(app + L"\\data\\bloodclip.log"); }
static std::string set_() { return slurp(app + L"\\data\\settings.json"); }
static bool has(const std::string &s, const char *k) { return s.find(k) != std::string::npos; }
static bool there(const W &p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
static std::vector<W> clips() { std::vector<W> o; WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((dir + L"\\clips\\*.mp4").c_str(), &fd); if (h != INVALID_HANDLE_VALUE) { do o.push_back(fd.cFileName); while (FindNextFileW(h, &fd)); FindClose(h); } return o; }
static void key(WORD v, int wait = 160) { PostMessageW(win, WM_KEYDOWN, v, 1 | MapVirtualKeyW(v, 0) << 16); Sleep(25); PostMessageW(win, WM_KEYUP, v, 0xC0000001 | MapVirtualKeyW(v, 0) << 16); Sleep(wait); }
static void type(const char *s) { for (; *s; s++) { PostMessageW(win, WM_CHAR, (BYTE)*s, 1); Sleep(25); } Sleep(200); }
static void shot(const char *n) {
    RECT r; GetWindowRect(win, &r); int w = r.right - r.left, h = r.bottom - r.top; HDC s = GetDC(0), d = CreateCompatibleDC(s); HBITMAP b = CreateCompatibleBitmap(s, w, h); HGDIOBJ o = SelectObject(d, b); PrintWindow(win, d, 2); SelectObject(d, o);
    Gdiplus::Bitmap g(b, 0); CLSID c; CLSIDFromString(L"{557CF406-1A04-11D3-9A73-0000F81EF32E}", &c); std::string q = n; g.Save((dir + L"\\out\\" + W(q.begin(), q.end()) + L".png").c_str(), &c, 0); DeleteObject(b); DeleteDC(d); ReleaseDC(0, s);
}
// ---- UI Automation helpers
typedef IUIAutomationElement El;
static W bstr(BSTR b) { W r = b ? b : L""; SysFreeString(b); return r; }
static W name(El *e) { BSTR b = 0; e->get_CurrentName(&b); return bstr(b); }
static std::vector<El *> all() { std::vector<El *> o; El *root = 0; if (FAILED(ua->ElementFromHandle(win, &root)) || !root) return o; IUIAutomationCondition *c = 0; ua->CreateTrueCondition(&c); IUIAutomationElementArray *a = 0; root->FindAll(TreeScope_Descendants, c, &a); int n = 0; if (a) a->get_Length(&n); for (int i = 0; i < n; i++) { El *e = 0; a->GetElement(i, &e); if (e) o.push_back(e); } if (a) a->Release(); c->Release(); root->Release(); return o; }
static El *find(const W &want, bool prefix = false) { El *hit = 0; for (El *e : all()) { W n = name(e); if (!hit && (prefix ? n.compare(0, want.size(), want) == 0 : n == want)) { CONTROLTYPEID t = 0; e->get_CurrentControlType(&t); if (t != UIA_TextControlTypeId && t != UIA_WindowControlTypeId) { hit = e; continue; } } e->Release(); } return hit; }
template <class P> static P *pat(El *e, PATTERNID id) { P *p = 0; if (e) e->GetCurrentPatternAs(id, __uuidof(P), (void **)&p); return p; }
static bool press(const W &want, bool prefix = false, int wait = 700) {
    El *e = 0; for (int i = 0; i < 12 && !e; i++) { e = find(want, prefix); if (!e) { key(VK_NEXT, 350); if (i == 6) Sleep(500); } } if (!e) return false; bool ok = false;
    if (auto *p = pat<IUIAutomationInvokePattern>(e, UIA_InvokePatternId)) { ok = SUCCEEDED(p->Invoke()); p->Release(); } else if (auto *t = pat<IUIAutomationTogglePattern>(e, UIA_TogglePatternId)) { ok = SUCCEEDED(t->Toggle()); t->Release(); }
    e->Release(); Sleep(wait); return ok;
}
static int toggled(const W &n) { int s = -1; if (El *e = find(n)) { if (auto *t = pat<IUIAutomationTogglePattern>(e, UIA_TogglePatternId)) { ToggleState v; if (SUCCEEDED(t->get_CurrentToggleState(&v))) s = v; t->Release(); } e->Release(); } return s; }
static W value(const W &n) { W r; if (El *e = find(n)) { BSTR h = 0; if (SUCCEEDED(e->get_CurrentHelpText(&h)) && h && *h) { r = bstr(h); e->Release(); return r; } if (auto *t = pat<IUIAutomationValuePattern>(e, UIA_ValuePatternId)) { BSTR b = 0; t->get_CurrentValue(&b); r = bstr(b); t->Release(); } e->Release(); } return r; }
static W focused() { for (El *e : all()) { BOOL f = FALSE; e->get_CurrentHasKeyboardFocus(&f); W n = name(e); e->Release(); if (f && !n.empty()) return n; } return L""; }

static bool launch(const W &exe, const wchar_t *args = L"", bool visible = true) {
    STARTUPINFOW si{}; si.cb = sizeof si; si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_SHOWNOACTIVATE; W c = L"\"" + exe + L"\" " + args, cwd = exe.substr(0, exe.rfind(L'\\')); if (!CreateProcessW(0, &c[0], 0, 0, 0, 0, 0, cwd.c_str(), &si, &pi)) return false; win = 0;
    return wait_for([&] { HWND h = 0; while ((h = FindWindowExW(0, h, 0, L"BloodClip"))) { DWORD p; GetWindowThreadProcessId(h, &p); if (p == pi.dwProcessId && (!visible || IsWindowVisible(h))) { win = h; return true; } } return false; }, 15000);
}
static HWND msgwnd(DWORD pid) { HWND h = 0; while ((h = FindWindowExW(0, h, L"BloodClipMsg", 0))) { DWORD p; GetWindowThreadProcessId(h, &p); if (!pid || p == pid) return h; } return 0; }
static bool quit(int ms = 9000) { PostMessageW(msgwnd(pi.dwProcessId), WM_COMMAND, 105, 0); bool ok = WaitForSingleObject(pi.hProcess, ms) == WAIT_OBJECT_0; if (!ok) { TerminateProcess(pi.hProcess, 1); WaitForSingleObject(pi.hProcess, 3000); } DWORD c = 9; GetExitCodeProcess(pi.hProcess, &c); CloseHandle(pi.hProcess); CloseHandle(pi.hThread); return ok && c == 0; }
static void back() { if (win) SetWindowPos(win, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); }
// The save hotkey without typing into whatever the user has in front: the key must already be taken, then Windows' message is delivered.
static void chord() { if (RegisterHotKey(0, 99, 7 | MOD_NOREPEAT, VK_F11)) { UnregisterHotKey(0, 99); return; } PostMessageW(msgwnd(pi.dwProcessId), WM_HOTKEY, 1, MAKELPARAM(7, VK_F11)); }
static std::string esc(const W &w) { std::string e; for (char c : u8(w)) { if (c == '\\') e += '\\'; e += c; } return e; }
static std::string source() { wchar_t e[MAX_PATH]; GetModuleFileNameW(0, e, MAX_PATH); return "window:" + u8(W(e).substr(dir.size() + 1)) + "|BloodClip test pattern"; }
static void settings(const W &a, const std::string &more) { CreateDirectoryW((a + L"\\data").c_str(), 0); if (FILE *t = _wfopen((a + L"\\data\\test-mode").c_str(), L"wb")) fclose(t); FILE *f = _wfopen((a + L"\\data\\settings.json").c_str(), L"wb"); fprintf(f, "{\"source\":\"%s\",\"dir\":\"%s\",\"hk_save\":%d,\"hk_pause\":0,\"hk_mic\":0,\"hk_show\":0,\"hk_voice\":0,\"seconds\":15,\"app_audio\":true,\"notify_sound\":false,\"welcomed\":true%s}", source().c_str(), esc(dir + L"\\clips").c_str(), 7 << 8 | VK_F11, more.c_str()); fclose(f); }

// ---- process measurements
static ULONGLONG cpu_time(HANDLE p) { FILETIME a, b, k, u; GetProcessTimes(p, &a, &b, &k, &u); auto q = [](FILETIME f) { return (ULONGLONG)f.dwHighDateTime << 32 | f.dwLowDateTime; }; return q(k) + q(u); }
struct Load { double cpu = 0, gpu = 0; int ram = 0; };
static Load measure(int ms) {
    Load l; SYSTEM_INFO si; GetSystemInfo(&si); PDH_HQUERY q = 0; PDH_HCOUNTER c = 0; W path = L"\\GPU Engine(pid_" + std::to_wstring(pi.dwProcessId) + L"_*)\\Utilization Percentage"; PdhOpenQueryW(0, 0, &q); PdhAddEnglishCounterW(q, path.c_str(), 0, &c); PdhCollectQueryData(q); ULONGLONG t0 = cpu_time(pi.hProcess), w0 = GetTickCount64(); int n = 0;
    for (int i = 0; i < ms / 1000; i++) { Sleep(1000); if (PdhCollectQueryData(q) == 0) { DWORD sz = 0, cnt = 0; PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE, &sz, &cnt, 0); std::vector<BYTE> b(sz + 8); auto *it = (PDH_FMT_COUNTERVALUE_ITEM_W *)b.data(); if (sz && !PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE, &sz, &cnt, it)) { double m = 0; for (DWORD k = 0; k < cnt; k++) if (!it[k].FmtValue.CStatus) m = std::max(m, it[k].FmtValue.doubleValue); l.gpu += m; n++; } } }
    l.cpu = (double)(cpu_time(pi.hProcess) - t0) / 100.0 / (double)(GetTickCount64() - w0) / si.dwNumberOfProcessors; if (n) l.gpu /= n; PdhCloseQuery(q); PROCESS_MEMORY_COUNTERS m; GetProcessMemoryInfo(pi.hProcess, &m, sizeof m); l.ram = (int)(m.WorkingSetSize >> 20); return l;
}
static void perf(const char *tag, const W &a) {
    char b[300]; settings(a, ",\"recording\":false"); DeleteFileW((a + L"\\data\\bloodclip.log").c_str()); double st[3]; for (int i = 0; i < 3; i++) { LARGE_INTEGER f, x, y; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&x); launch(a + L"\\BloodClip.exe"); QueryPerformanceCounter(&y); st[i] = (y.QuadPart - x.QuadPart) * 1000.0 / f.QuadPart; back(); Sleep(1500); if (i < 2) quit(); } std::sort(st, st + 3); Sleep(5000);
    Load idle = measure(8000); ShowWindow(win, SW_HIDE); Sleep(1500); Load tray = measure(6000); quit(); settings(a, ",\"recording\":true"); launch(a + L"\\BloodClip.exe"); back(); Sleep(18000); Load rec = measure(10000); ShowWindow(win, SW_HIDE); Sleep(1000); Load hid = measure(10000); for (int i = 0; i < 5; i++) { chord(); Sleep(1500); } std::string l = slurp(a + L"\\data\\bloodclip.log"); double sum = 0; int n = 0; size_t i = 0; while ((i = l.find("s, ", l.find("saved ", i))) != std::string::npos && n < 50) { int ms; if (sscanf(l.c_str() + i, "s, %d ms", &ms) == 1) { sum += ms; n++; } i += 3; if (l.find("saved ", i) == std::string::npos) break; } quit();
    snprintf(b, sizeof b, "perf %s: window after %.0f ms | paused, open: cpu %.2f%% gpu %.1f%% ram %d MB | paused, tray: cpu %.2f%% | recording 1080p60, open: cpu %.2f%% gpu %.1f%% ram %d MB | recording, tray: cpu %.2f%% gpu %.1f%% | save %.1f ms mean of %d", tag, st[1], idle.cpu, idle.gpu, idle.ram, tray.cpu, rec.cpu, rec.gpu, rec.ram, hid.cpu, hid.gpu, n ? sum / n : -1.0, n); info(b); for (auto &c : clips()) DeleteFileW((dir + L"\\clips\\" + c).c_str());
}
static DWORD run(W c, int ms = 60000) { STARTUPINFOW si{}; si.cb = sizeof si; si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE; PROCESS_INFORMATION p; if (!CreateProcessW(0, &c[0], 0, 0, 0, CREATE_NO_WINDOW, 0, dir.c_str(), &si, &p)) return 9999; DWORD r = 9998; if (WaitForSingleObject(p.hProcess, ms) == WAIT_OBJECT_0) GetExitCodeProcess(p.hProcess, &r); CloseHandle(p.hProcess); CloseHandle(p.hThread); return r; }
static W known(REFKNOWNFOLDERID id) { PWSTR p = 0; W r; if (SUCCEEDED(SHGetKnownFolderPath(id, 0, 0, &p))) r = p; CoTaskMemFree(p); return r; }
static W reg(const wchar_t *k, const wchar_t *v) { wchar_t b[1024] = L""; DWORD n = sizeof b; return RegGetValueW(HKEY_CURRENT_USER, k, v, RRF_RT_REG_SZ, 0, b, &n) ? W() : W(b); }
static const wchar_t *RUN = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", *UN = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\BloodClip";
static void copy_tree(const W &a, const W &b) { CreateDirectoryW(b.c_str(), 0); WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((a + L"\\*").c_str(), &fd); if (h == INVALID_HANDLE_VALUE) return; do { W n = fd.cFileName; if (n == L"." || n == L".." || n == L"data") continue; if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) copy_tree(a + L"\\" + n, b + L"\\" + n); else CopyFileW((a + L"\\" + n).c_str(), (b + L"\\" + n).c_str(), FALSE); } while (FindNextFileW(h, &fd)); FindClose(h); }

// ---- memory: what Task Manager shows (private working set), next to everything the process has asked for
struct Mem { double task, priv, ws; }; static int longest;
static Mem mem() { struct { PROCESS_MEMORY_COUNTERS_EX c; SIZE_T pws; ULONG64 sh; } m{}; m.c.cb = sizeof m; if (!GetProcessMemoryInfo(pi.hProcess, (PROCESS_MEMORY_COUNTERS *)&m, sizeof m)) { m.c.cb = sizeof m.c; GetProcessMemoryInfo(pi.hProcess, (PROCESS_MEMORY_COUNTERS *)&m.c, sizeof m.c); } return {m.pws / 1048576.0, m.c.PrivateUsage / 1048576.0, m.c.WorkingSetSize / 1048576.0}; }
static void meter(const char *tag, const char *what, int secs, bool list = true) {
    ULONGLONG c0 = cpu_time(pi.hProcess), w0 = GetTickCount64(); IO_COUNTERS a{}, z{}; GetProcessIoCounters(pi.hProcess, &a); double top = 0, sum = 0, late = 0; int n = 0, over = 0, row = 0; Mem m{}; SYSTEM_INFO si; GetSystemInfo(&si); std::string l; char b[400];
    for (int i = 0; i < secs * 4; i++) { Sleep(250); m = mem(); top = std::max(top, m.task); if (i >= secs * 2) late = std::max(late, m.task); row = m.task > 20 ? row + 1 : 0; longest = std::max(longest, row); sum += m.task; n++; over += m.task > 20; if (i % 4 == 3) { snprintf(b, sizeof b, " %.1f", m.task); l += b; } }
    GetProcessIoCounters(pi.hProcess, &z); 
    snprintf(b, sizeof b, "%s | %-34s task manager: mean %.1f, peak %.1f, peak in 2nd half %.1f MB, over 20 MB in %d of %d looks | private bytes %.1f | total ws %.1f | cpu %.2f%% | wrote %.1f MB", tag, what, sum / n, top, late, over, n, m.priv, m.ws, (double)(cpu_time(pi.hProcess) - c0) / 100.0 / (double)(GetTickCount64() - w0) / si.dwNumberOfProcessors, (z.WriteTransferCount - a.WriteTransferCount) / 1048576.0); info(b); if (list) info("    each second:" + l);
}
static void memory(const char *tag, const W &a) {
    settings(a, ",\"recording\":false"); DeleteFileW((a + L"\\data\\bloodclip.log").c_str()); launch(a + L"\\BloodClip.exe"); back(); meter(tag, "paused, window open", 20); ShowWindow(win, SW_HIDE); meter(tag, "paused, tray", 12); quit();
    settings(a, ",\"recording\":true"); launch(a + L"\\BloodClip.exe"); back(); meter(tag, "recording 1080p60, window open", 40); size_t c = clips().size();
    for (int i = 0; i < 3; i++) { chord(); meter(tag, "  saving a 15 s clip", 5); } info("clips saved: " + std::to_string(clips().size() - c));
    ShowWindow(win, SW_HIDE); meter(tag, "recording 1080p60, tray", 40); for (int i = 0; i < 2; i++) { chord(); meter(tag, "  saving from the tray", 5); } ShowWindow(win, SW_SHOWNOACTIVATE); back(); meter(tag, "window open again", 12);
    if (press(L"Clips")) { shot("clips-page"); meter(tag, "clips page", 8); shot("clips-page-later"); if (press(L"Play BloodClip test pattern", true, 500)) meter(tag, "playing a clip while recording", 12); else info("play button not found"); shot("playing"); info(has(log_(), "on the graphics card") ? "    frames stayed on the graphics card" : "    frames went through memory"); } info(quit() ? "closed normally" : "did not close normally");
    settings(a, ",\"recording\":true"); { W p = a + L"\\data\\settings.json"; std::string s = slurp(p); size_t i = s.find("\"seconds\":15"); s.replace(i, 12, "\"seconds\":120"); FILE *f = _wfopen(p.c_str(), L"wb"); fwrite(s.data(), 1, s.size(), f); fclose(f); }
    launch(a + L"\\BloodClip.exe", L"--tray", false); Sleep(500); meter(tag, "recording 1080p60, 2 minute replay", 130, false); chord(); meter(tag, "  saving a 2 minute clip", 8); quit();
    std::string l = log_(); for (size_t i = 0; (i = l.find("saved ", i)) != std::string::npos; i++) if (l.find("overlay", i > 9 ? i - 24 : 0) > i) info("    " + l.substr(i, l.find('\n', i) - i)); for (auto &x : clips()) DeleteFileW((dir + L"\\clips\\" + x).c_str());
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    wchar_t e[MAX_PATH]; GetModuleFileNameW(0, e, MAX_PATH); dir = e; dir.resize(dir.find_last_of(L'\\')); app = dir + L"\\app"; SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); CoInitializeEx(0, COINIT_MULTITHREADED); CoCreateInstance(__uuidof(CUIAutomation), 0, CLSCTX_ALL, __uuidof(IUIAutomation), (void **)&ua);
    for (const wchar_t *k : {L"\\out", L"\\clips"}) CreateDirectoryW((dir + k).c_str(), 0); rep = _wfopen((dir + L"\\out\\report-ui.txt").c_str(), L"wb"); ULONG_PTR gp; Gdiplus::GdiplusStartupInput gi; Gdiplus::GdiplusStartup(&gp, &gi, 0); { OSVERSIONINFOEXW v{}; v.dwOSVersionInfoSize = sizeof v; ((LONG(WINAPI *)(OSVERSIONINFOEXW *))(void *)GetProcAddress(GetModuleHandleW(L"ntdll"), "RtlGetVersion"))(&v); info("Windows build " + std::to_string(v.dwBuildNumber) + ", display scale " + std::to_string(GetDpiForSystem() * 100 / 96) + "%, administrator: " + (IsUserAnAdmin() ? "yes" : "no")); }
    // A copy the user is running is left alone: test copies use their own mutex, and the parts that would close it are skipped.
    bool other = false; if (HWND h = msgwnd(0)) { DWORD id; GetWindowThreadProcessId(h, &id); wchar_t b[MAX_PATH] = L"?"; DWORD n = MAX_PATH; HANDLE q = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, id); if (q) { QueryFullProcessImageNameW(q, 0, b, &n); CloseHandle(q); } other = !wait_for([] { return !msgwnd(0); }, 4000); info(std::string(other ? "a user copy is running and is left alone: " : "waited for the previous test to close: ") + u8(b)); }
    for (auto &c : clips()) DeleteFileW((dir + L"\\clips\\" + c).c_str()); busy = wcsstr(wcsrchr(e, L'\\'), L"mem") != 0; std::thread pt(pattern_thread); wait_for([] { return hw != nullptr; }, 5000);
    if (wcsstr(wcsrchr(e, L'\\'), L"mem")) { // ui_test.exe renamed mem_test.exe: only the memory meter
        W now = app; if (there(dir + L"\\old\\BloodClip.exe")) { app = dir + L"\\old"; memory("before", app); app = now; longest = 0; } memory("now", app); check(longest < 4, "at_most_20_mb_in_task_manager", "longest time above: " + std::to_string(longest * 250) + " ms");
        check(!there(app + L"\\data\\replay.tmp"), "replay_file_erased"); info(std::to_string(passed) + " passed, " + std::to_string(failed) + " failed"); info("done"); fclose(rep); ExitProcess(failed); }
    if (there(dir + L"\\v1\\BloodClip.exe")) perf("before", dir + L"\\v1"); perf("1.2", app);

    // ---- first run asks before recording anything
    DeleteFileW((app + L"\\data\\settings.json").c_str()); DeleteFileW((app + L"\\data\\bloodclip.log").c_str()); check(launch(app + L"\\BloodClip.exe"), "first_run_opens"); back(); Sleep(2500); check(!has(log_(), "status 2") && find(L"Start recording"), "first_run_records_nothing_until_started"); shot("01-welcome"); quit();
    // ---- main run
    settings(app, ""); DeleteFileW((app + L"\\data\\bloodclip.log").c_str()); launch(app + L"\\BloodClip.exe"); back(); check(wait_for([] { return has(log_(), "status 2"); }, 15000), "records_test_window"); Sleep(4000);
    check(press(L"Save clip, last 15 seconds", false, 0) && wait_for([] { return clips().size() == 1; }, 5000), "save_button_writes_clip"); Sleep(2500); shot("02-home"); check(wait_for([] { return has(log_(), "overlay \"Clip saved \xC2\xB7 "); }, 2000), "overlay_shows_real_length", [] { std::string l = log_(); size_t i = l.find("overlay \""); return i == std::string::npos ? std::string() : l.substr(i, l.find('\n', i) - i); }());
    // every page: each control must have a name and a role a screen reader can announce
    { const wchar_t *pages[] = {L"Clips", L"Recording", L"Audio", L"Voice clipping", L"Hotkeys", L"Overlay & sounds", L"Storage", L"Appearance", L"Accessibility", L"General", L"Home"}; int bad = 0, total = 0, small = 0; std::string which; double k = GetDpiForWindow(win) / 96.0;
      for (auto p : pages) { if (!press(p)) { bad++; which += " missing page " + u8(p); continue; } for (El *x : all()) { CONTROLTYPEID t = 0; x->get_CurrentControlType(&t); if (t == UIA_ButtonControlTypeId || t == UIA_CheckBoxControlTypeId || t == UIA_RadioButtonControlTypeId || t == UIA_EditControlTypeId) { total++; if (name(x).empty()) { bad++; which += " unnamed on " + u8(p); } RECT r; x->get_CurrentBoundingRectangle(&r); if (r.right > r.left && ((r.right - r.left) < 23.5 * k || (r.bottom - r.top) < 23.5 * k)) small++; } x->Release(); } std::string n = "p-" + u8(p); for (char &c : n) if (c == ' ' || c == '&') c = '_'; shot(n.c_str()); }
      check(!bad && total > 80, "every_control_has_a_name", std::to_string(total) + " controls on 11 pages" + which); check(!small, "targets_at_least_24px", std::to_string(small) + " smaller"); }
    press(L"Recording"); { int a = toggled(L"Show the mouse cursor"); press(L"Show the mouse cursor"); int b = toggled(L"Show the mouse cursor"); check(a == 1 && b == 0 && wait_for([] { return has(set_(), "\"cursor\": false"); }, 1500), "switch_state_is_exposed", std::to_string(a) + " -> " + std::to_string(b)); press(L"Show the mouse cursor"); }
    press(L"Overlay & sounds"); { if (El *s = find(L"Size")) { s->SetFocus(); s->Release(); } Sleep(300); W v0 = value(L"Size"); key(VK_RIGHT, 500); W v1 = value(L"Size"); key(VK_HOME, 500); W v2 = value(L"Size"); key(VK_END, 900); W v3 = value(L"Size"); check(v0 == L"100 %" && v1 == L"105 %" && v2 == L"80 %" && v3 == L"150 %" && wait_for([] { return has(set_(), "\"ovl_size\": 150"); }, 2500), "slider_keyboard_and_value", u8(v0 + L", Right " + v1 + L", Home " + v2 + L", End " + v3)); press(L"Reset this page"); check(wait_for([] { return has(set_(), "\"ovl_size\": 100"); }, 2000), "reset_page"); }
    { press(L"Overlay & sounds"); std::set<W> seen; W first; bool wrapped = false; int n = 0; for (; n < 90 && !wrapped; n++) { key(VK_TAB, 90); W f = focused(); if (f.empty()) continue; if (first.empty()) first = f; else if (f == first && seen.size() > 15) wrapped = true; seen.insert(f); } bool last = seen.count(L"Reset this page") > 0; check(wrapped && last && seen.size() > 25, "tab_reaches_everything_and_wraps", std::to_string(seen.size()) + " distinct stops in " + std::to_string(n) + " presses, reached the last button: " + (last ? "yes" : "no")); }
    for (auto t : {std::make_pair(L"Ocean theme", "\"theme\": \"ocean\""), std::make_pair(L"High contrast theme", "\"theme\": \"contrast\""), std::make_pair(L"Arctic Light theme", "\"theme\": \"arctic\"")}) { press(L"Appearance", false, 400); bool ok = press(t.first) && wait_for([&] { return has(set_(), t.second); }, 2000); check(ok, "theme_applies_and_persists", u8(t.first)); shot(("t-" + std::string(t.second + 10, 5)).c_str()); }
    // ---- library
    press(L"Clips"); { bool ok = press(L"Play BloodClip test pattern", true, 2500); shot("03-player"); check(ok && !has(log_(), "playback:") && find(L"Pause video"), "playback_starts"); press(L"Pause video"); check(find(L"Play video"), "playback_pauses"); press(L"Add to favorites"); check(has(set_(), "BloodClip test pattern_"), "favorite_persists"); press(L"Rename"); Sleep(300); check(focused() == L"Clip name", "rename_dialog_takes_focus", u8(focused())); key(VK_END, 100); type(" renamed"); key(VK_RETURN, 1200); check(wait_for([] { auto c = clips(); return c.size() == 1 && c[0].find(L"renamed") != W::npos; }, 3000) && has(set_(), "renamed"), "rename_keeps_favorite"); }
    press(L"Clips"); press(L"Home"); press(L"Clips"); press(L"More actions"); press(L"Delete"); Sleep(300); check(focused() == L"Keep clip", "delete_dialog_focuses_safe_choice", u8(focused())); shot("04-delete"); key(VK_ESCAPE, 600); check(!find(L"Keep clip") && clips().size() == 1, "escape_closes_dialog"); check(!focused().empty(), "focus_returns_after_dialog", u8(focused()));
    // ---- tray, hotkey, single instance
    PostMessageW(win, WM_CLOSE, 0, 0); check(wait_for([] { return !IsWindowVisible(win); }, 3000) && WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT, "close_hides_to_tray"); Sleep(800); for (int t = 0; t < 4 && clips().size() < 2; t++) { chord(); wait_for([] { return clips().size() == 2; }, 2500); } check(clips().size() == 2, "hotkey_and_overlay_while_hidden"); check(run(L"\"" + app + L"\\BloodClip.exe\"", 6000) == 0 && wait_for([] { return IsWindowVisible(win) != 0; }, 3000), "second_launch_reopens_window"); back(); Sleep(900);
    press(L"Clips"); size_t n0 = clips().size(); press(L"More actions"); press(L"Delete"); press(L"Delete", false, 1500); check(wait_for([&] { return clips().size() == n0 - 1; }, 4000), "delete_to_recycle_bin", std::to_string(n0) + " -> " + std::to_string(clips().size()));
    // ---- startup entry, restored afterwards
    { W old = reg(RUN, L"BloodClip"); press(L"General"); int was = toggled(L"Start with Windows"); if (was == 1) press(L"Start with Windows"); press(L"Start with Windows"); W on = reg(RUN, L"BloodClip"); check(on.find(app) != W::npos && on.find(L"--tray") != W::npos, "startup_registers", u8(on.substr(on.rfind(L'\\') + 1))); press(L"Start with Windows"); check(reg(RUN, L"BloodClip").empty(), "startup_unregisters"); HKEY k; if (!old.empty() && !RegOpenKeyExW(HKEY_CURRENT_USER, RUN, 0, KEY_SET_VALUE, &k)) { RegSetValueExW(k, L"BloodClip", 0, REG_SZ, (BYTE *)old.c_str(), (DWORD)(old.size() + 1) * 2); RegCloseKey(k); } check(reg(RUN, L"BloodClip") == old, "startup_original_restored"); }
    RECT w0; GetWindowRect(win, &w0); MoveWindow(win, w0.left + 60, w0.top + 40, w0.right - w0.left + 80, w0.bottom - w0.top, TRUE); Sleep(2500); GetWindowRect(win, &w0); check(quit(), "quit_is_clean"); launch(app + L"\\BloodClip.exe"); back(); Sleep(2500); { RECT w1; GetWindowRect(win, &w1); check(std::abs(w1.left - w0.left) < 12 && std::abs(w1.right - w0.right) < 24 && has(set_(), "\"theme\": \"arctic\""), "window_and_settings_survive_restart"); } quit();
    DeleteFileW((app + L"\\data\\bloodclip.log").c_str()); launch(app + L"\\BloodClip.exe", L"--tray", false); check(wait_for([] { return has(log_(), "status 2"); }, 12000) && win && !IsWindowVisible(win), "tray_start_records_without_window"); check(run(L"\"" + app + L"\\BloodClip.exe\" --tray", 6000) == 0 && WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT, "no_second_copy"); check(quit(), "exit_after_tray_start");
    launch(app + L"\\BloodClip.exe"); back(); Sleep(1500); PostMessageW(win, WM_CLOSE, 0, 0); Sleep(4000); check(!IsWindowVisible(win) && quit(), "exit_from_tray_after_closing_the_window"); // the toolkit once stopped its clock here
    // ---- spaces and non-English letters in every path
    { W u = dir + L"\\Tëst Üser 日本 клип"; copy_tree(app, u); W keep_app = app, keep_dir = dir; settings(u, ""); { std::string s = slurp(u + L"\\data\\settings.json"); std::string a = esc(dir + L"\\clips"), b = esc(u + L"\\my clips é"); s.replace(s.find(a), a.size(), b); FILE *f = _wfopen((u + L"\\data\\settings.json").c_str(), L"wb"); fwrite(s.data(), 1, s.size(), f); fclose(f); } app = u; bool ok = launch(u + L"\\BloodClip.exe"); back(); wait_for([] { return has(log_(), "status 2"); }, 12000); Sleep(3000); chord(); WIN32_FIND_DATAW fd; bool got = wait_for([&] { HANDLE h = FindFirstFileW((u + L"\\my clips é\\*.mp4").c_str(), &fd); if (h == INVALID_HANDLE_VALUE) return false; FindClose(h); return true; }, 5000); Sleep(800); check(ok && got && there(u + L"\\data\\settings.json"), "non_english_paths_with_spaces"); quit(); app = keep_app; }
    alive = false; pt.join();
    // ---- installer, in its own folder. Skipped when BloodClip is already installed, so that copy is never touched.
    W setup = dir + L"\\setup\\BloodClip-Setup.exe", to = dir + L"\\installed here", lnk = known(FOLDERID_Programs) + L"\\BloodClip.lnk", desk = known(FOLDERID_Desktop) + L"\\BloodClip.lnk"; if (other || !reg(UN, L"DisplayName").empty() || there(lnk) || there(desk)) info("BLOCKED installer: BloodClip is already installed or running on this account"); else if (there(setup)) {
        check(run(L"\"" + setup + L"\" /S /DESKTOP \"/DIR=" + to + L"\"") == 0 && there(to + L"\\BloodClip.exe") && there(to + L"\\assets\\sounds\\saved.wav") && there(to + L"\\Uninstall.exe"), "installer_installs"); check(there(lnk) && there(desk), "installer_shortcuts", "Start menu and desktop"); check(reg(UN, L"DisplayVersion") == L"1.1.0" && reg(UN, L"InstallLocation") == to, "installer_listed_in_apps");
        CreateDirectoryW((to + L"\\data").c_str(), 0); W keep_app = app; app = to; settings(to, ",\"recording\":false"); bool ok = launch(to + L"\\BloodClip.exe"); back(); Sleep(2000); HICON ic = (HICON)SendMessageW(win, WM_GETICON, ICON_BIG, 0); check(ok && ic, "installed_app_runs_with_icon"); DWORD r = run(L"\"" + setup + L"\" /S \"/DIR=" + to + L"\"", 30000); check(r == 0 && WaitForSingleObject(pi.hProcess, 100) == WAIT_OBJECT_0 && has(slurp(to + L"\\data\\settings.json"), "\"recording\": false"), "installer_upgrades_a_running_copy_keeps_settings", "exit " + std::to_string(r)); app = keep_app;
        size_t before = clips().size(); r = run(L"\"" + to + L"\\Uninstall.exe\" /S"); Sleep(500); check(r == 0 && !there(to + L"\\BloodClip.exe") && !there(to + L"\\Uninstall.exe") && !there(lnk) && !there(desk) && reg(UN, L"DisplayName").empty(), "uninstaller_removes_app_and_shortcuts"); check(clips().size() == before && there(to + L"\\data\\settings.json"), "uninstaller_keeps_clips_and_settings"); }
    // ---- Windows scripts
    if (there(dir + L"\\src\\build.ps1")) { W ps = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"" + dir + L"\\src\\"; DWORD a = run(L"cmd.exe /c \"" + ps + L"build.ps1\" > \"" + dir + L"\\out\\build-ps1.txt\" 2>&1\"", 600000), b = run(L"cmd.exe /c \"" + ps + L"test.ps1\" -LogicOnly > \"" + dir + L"\\out\\test-ps1.txt\" 2>&1\"", 600000), c = run(L"cmd.exe /c \"" + ps + L"build.ps1\" -PackageOnly > \"" + dir + L"\\out\\package-ps1.txt\" 2>&1\"", 300000); info("build.ps1 exit " + std::to_string(a) + ", test.ps1 -LogicOnly exit " + std::to_string(b) + ", build.ps1 -PackageOnly exit " + std::to_string(c)); }
    fprintf(rep, "DONE passed %d failed %d\n", passed, failed); fclose(rep); return failed;
}
