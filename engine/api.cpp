// C ABI consumed by the Blood application: init, text commands, text queries, pixel queries.
#include "core.h"
#include <cstdarg>
#include <shellapi.h>
#include <shlobj.h>
#include <knownfolders.h>

Shared G; HINSTANCE g_inst; static std::vector<std::thread> threads; static HANDLE mutex_h; static FILE *log_f; static std::mutex log_mu;
static std::mutex list_mu; static std::string sources = "[]", mics = "[]", encoders = "[]"; static std::atomic<bool> listing{false}; static std::atomic<int> list_rev{0}; static std::atomic<int> voice_test_until{0};

std::string fmt(const char *f, ...) { va_list a; va_start(a, f); va_list b; va_copy(b, a); int n = vsnprintf(0, 0, f, a); va_end(a); std::string s(n > 0 ? n : 0, 0); vsnprintf(&s[0], s.size() + 1, f, b); va_end(b); return s; }
std::string jesc(const std::string &s) { std::string o; for (unsigned char c : s) { if (c == '"' || c == '\\') { o += '\\'; o += (char)c; } else if (c < 32) o += ' '; else o += (char)c; } return o; }
void logf(const char *f, ...) { char b[1024]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); std::lock_guard<std::mutex> l(log_mu); if (log_f) { SYSTEMTIME t; GetLocalTime(&t); fprintf(log_f, "%02d:%02d:%02d.%03d %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, b); fflush(log_f); } }
Config cfg_copy() { std::lock_guard<std::mutex> l(G.mu); return G.cfg; }
void set_message(int st, const std::string &m) { { std::lock_guard<std::mutex> l(G.mu); if (G.message != m) G.message = m; } if (G.status.exchange(st) != st) logf("status %d %s", st, m.c_str()); }
void push_event(const std::string &e) { std::lock_guard<std::mutex> l(G.mu); if (G.events.size() < 200) G.events.push_back(e); }

static std::vector<std::string> split(const std::string &s, char d) { std::vector<std::string> o(1); for (char c : s) if (c == d) o.push_back(""); else o.back() += c; return o; }
static void set_startup(bool on) {
    HKEY k; if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &k)) return;
    if (on) { wchar_t e[MAX_PATH]; GetModuleFileNameW(0, e, MAX_PATH); std::wstring v = L"\"" + std::wstring(e) + L"\" --tray"; RegSetValueExW(k, L"BloodClip", 0, REG_SZ, (BYTE *)v.c_str(), (DWORD)(v.size() + 1) * 2); } else RegDeleteValueW(k, L"BloodClip");
    RegCloseKey(k);
}
static void pick_folder() {
    std::thread([] {
        CoInitializeEx(0, COINIT_APARTMENTTHREADED); { Com<IFileOpenDialog> d; Com<IShellItem> it; LPWSTR s = 0;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, 0, CLSCTX_ALL, __uuidof(IFileOpenDialog), d.vput()))) {
            d->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST); d->SetTitle(L"Choose where clips are saved"); Com<IShellItem> cur; if (SUCCEEDED(SHCreateItemFromParsingName(wide(cfg_copy().s("dir")).c_str(), 0, __uuidof(IShellItem), cur.vput()))) d->SetFolder(cur);
            if (d->Show(G.main_hwnd) == S_OK && SUCCEEDED(d->GetResult(it.put())) && SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &s))) { push_event("folder\t" + utf8(s)); CoTaskMemFree(s); } } }
        CoUninitialize(); }).detach();
}
static void pick_sound(const std::string &ev) {
    std::thread([ev] {
        CoInitializeEx(0, COINIT_APARTMENTTHREADED); { Com<IFileOpenDialog> d; Com<IShellItem> it; LPWSTR s = 0; COMDLG_FILTERSPEC f[] = {{L"Sound files", L"*.wav;*.mp3;*.m4a;*.wma;*.flac"}};
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, 0, CLSCTX_ALL, __uuidof(IFileOpenDialog), d.vput()))) {
            d->SetFileTypes(1, f); d->SetTitle(L"Choose a sound"); if (d->Show(G.main_hwnd) == S_OK && SUCCEEDED(d->GetResult(it.put())) && SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &s))) { std::string p = utf8(s); CoTaskMemFree(s); push_event("sound\t" + ev + "\t" + (sound_readable(p) ? p : "")); } } }
        CoUninitialize(); }).detach();
}
static bool writable(const std::string &d) { std::wstring w = wide(d); SHCreateDirectoryExW(0, w.c_str(), 0); std::wstring t = w + L"\\.bloodclip-write-test"; HANDLE h = CreateFileW(t.c_str(), GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE | FILE_ATTRIBUTE_HIDDEN, 0); if (h == INVALID_HANDLE_VALUE) return false; CloseHandle(h); return true; }

#define API extern "C" __declspec(dllexport)
static std::string arg(const uint8_t *p, size_t n) { return std::string((const char *)p, n); }
static uint64_t give(const std::string &s, uint8_t *o, size_t cap) { if (s.size() <= cap) memcpy(o, s.data(), s.size()); return s.size(); }

// 0 ok, 1 another instance is running (it has been brought to the front)
API int32_t bc_init(const uint8_t *data, size_t n, uint32_t flags) {
    G.test = (flags & 1) || GetFileAttributesW((wide(arg(data, n)) + L"\\test-mode").c_str()) != INVALID_FILE_ATTRIBUTES;
    if (!(flags & 1)) mutex_h = CreateMutexW(0, TRUE, G.test ? L"Local\\BloodClip.Test" : L"Local\\BloodClip.SingleInstance"); // flag 1: test harness
    if (!(flags & 1) && GetLastError() == ERROR_ALREADY_EXISTS) { HWND h = FindWindowW(L"BloodClipMsg", 0); if (h) { DWORD p; GetWindowThreadProcessId(h, &p); AllowSetForegroundWindow(p); PostMessageW(h, WM_APP + 4, 0, 0); } return 1; }
    G.data_dir = arg(data, n); std::wstring w = wide(G.data_dir); SHCreateDirectoryExW(0, w.c_str(), 0);
    { std::wstring lp = w + L"\\bloodclip.log"; WIN32_FILE_ATTRIBUTE_DATA fa; if (GetFileAttributesExW(lp.c_str(), GetFileExInfoStandard, &fa) && fa.nFileSizeLow > (2u << 20)) MoveFileExW(lp.c_str(), (lp + L".old").c_str(), MOVEFILE_REPLACE_EXISTING); log_f = _wfopen(lp.c_str(), L"ab"); }
    logf("---- BloodClip engine start"); G.epoch = now100();
    return 0;
}
API void bc_start() {
    HANDLE ev = CreateEventW(0, TRUE, FALSE, 0); threads.emplace_back(shell_thread, ev); WaitForSingleObject(ev, 5000); CloseHandle(ev);
    PostMessageW(G.msg_hwnd, WM_APP + 2, 0, 0);
    threads.emplace_back(overlay_thread); threads.emplace_back(video_thread); threads.emplace_back(audio_thread); threads.emplace_back(save_thread); threads.emplace_back(voice_thread); threads.emplace_back(library_thread); threads.emplace_back(memory_thread); lib_scan(); preload_sounds();
}
API void bc_shutdown() {
    logf("shutdown"); player_shutdown(); G.quit = true; if (G.msg_hwnd) PostMessageW(G.msg_hwnd, WM_CLOSE, 0, 0);
    for (auto &t : threads) if (t.joinable()) t.join(); threads.clear(); spool_close(); if (log_f) { fclose(log_f); log_f = 0; } if (mutex_h) CloseHandle(mutex_h);
}
// Tab separated command. Returns 1 on success.
API int32_t bc_cmd(const uint8_t *p, size_t n) {
    auto a = split(arg(p, n), '\t'); const std::string &c = a[0]; auto at = [&](size_t i) { return i < a.size() ? a[i] : std::string(); };
    if (c == "cfg") { // cfg \t key=value ...
        bool video = false, hk = false, voice = false, scan = false, snd = false; {
            std::lock_guard<std::mutex> l(G.mu);
            for (size_t i = 1; i < a.size(); i++) { size_t e = a[i].find('='); if (e == std::string::npos) continue; std::string k = a[i].substr(0, e), v = a[i].substr(e + 1); auto &o = G.cfg.kv[k]; if (o == v) continue; o = v;
                if (k == "fps" || k == "height" || k == "kbps" || k == "codec" || k == "encoder" || k == "source" || k == "cursor" || k == "recording") video = true;
                if (k.compare(0, 3, "hk_") == 0) hk = true; if (k == "phrases" || k == "voice_sens" || k == "mic_dev") voice = true; if (k == "dir") scan = true; if (k == "snd_vol" || k.compare(0, 9, "snd_file_") == 0) snd = true; } }
        if (video) G.restart_video = true; if (voice) G.restart_voice = true; if (hk && G.msg_hwnd) PostMessageW(G.msg_hwnd, WM_APP + 2, 0, 0); if (scan) lib_scan(); if (snd) preload_sounds(); return 1; }
    if (c == "save") { request_save("button"); return 1; }
    if (c == "attach") { attach_main(at(1)); return 1; }
    if (c == "startup") { set_startup(at(1) == "1"); return 1; }
    if (c == "scan") { lib_scan(); return 1; }
    if (c == "lists") { if (!listing.exchange(true)) std::thread([] { CoInitializeEx(0, COINIT_MULTITHREADED); MFStartup(MF_VERSION, MFSTARTUP_FULL); std::string s = list_sources_json(), m = list_mics_json(); static std::string e; if (e.empty()) e = list_encoders_json(); { std::lock_guard<std::mutex> l(list_mu); sources = s; mics = m; encoders = e; } list_rev++; MFShutdown(); CoUninitialize(); listing = false; }).detach(); return 1; }
    if (c == "pick_folder") { pick_folder(); return 1; }
    if (c == "writable") return writable(at(1));
    if (c == "open") { std::wstring w = wide(at(1)); SHCreateDirectoryExW(0, w.c_str(), 0); return (INT_PTR)ShellExecuteW(0, L"open", w.c_str(), 0, 0, SW_SHOWNORMAL) > 32; }
    if (c == "reveal") { std::wstring w = wide(at(1)); if (GetFileAttributesW(w.c_str()) == INVALID_FILE_ATTRIBUTES) return 0; return (INT_PTR)ShellExecuteW(0, 0, L"explorer.exe", (L"/select,\"" + w + L"\"").c_str(), 0, SW_SHOWNORMAL) > 32; }
    if (c == "delete") { // to the Recycle Bin; only .mp4 files directly inside the clip folder
        std::string f = at(1), d = cfg_copy().s("dir"); if (f.size() < 5 || _stricmp(f.c_str() + f.size() - 4, ".mp4") || f.compare(0, d.size() + 1, d + "\\") || f.find('\\', d.size() + 1) != std::string::npos) return 0;
        std::wstring w = wide(f); w += L'\0'; SHFILEOPSTRUCTW o{}; o.wFunc = FO_DELETE; o.pFrom = w.c_str(); o.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI; bool ok = SHFileOperationW(&o) == 0 && !o.fAnyOperationsAborted; lib_scan(); return ok; }
    if (c == "rename") { std::wstring f = wide(at(1)), t = wide(at(2)); if (GetFileAttributesW(t.c_str()) != INVALID_FILE_ATTRIBUTES) return 0; bool ok = MoveFileW(f.c_str(), t.c_str()); lib_scan(); return ok; }
    if (c == "swap") return MoveFileExW(wide(at(1)).c_str(), wide(at(2)).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (c == "capture_key") { begin_hotkey_capture(); return 1; }
    if (c == "mic_preview") { G.mic_preview = at(1) == "1"; return 1; }
    if (c == "voice_test") { G.voice_test = at(1) == "1"; return 1; }
    if (c == "toast") { toast(at(1).c_str(), at(2)); return 1; }
    if (c == "sound") return play_sound(at(1).c_str(), at(2) == "preview");
    if (c == "pick_sound") { pick_sound(at(1)); return 1; }
    if (c == "player" && a.size() > 1) { player_cmd(a); return 1; }
    if (c == "caption") { if (HWND h = G.main_hwnd) { typedef HRESULT(WINAPI * F)(HWND, DWORD, LPCVOID, DWORD); static F f = (F)(void *)GetProcAddress(LoadLibraryW(L"dwmapi.dll"), "DwmSetWindowAttribute"); DWORD v = strtoul(at(1).c_str(), 0, 16), t = strtoul(at(2).c_str(), 0, 16); auto sw = [](DWORD x) { return (x & 255) << 16 | (x & 0xFF00) | (x >> 16 & 255); }; COLORREF b = sw(v), x = sw(t); BOOL dark = at(3) != "1"; if (f) { f(h, 20, &dark, 4); f(h, 35, &b, 4); f(h, 36, &x, 4); f(h, 34, &b, 4); } } return 1; }
    if (c == "place") { auto v = split(at(1), ','); HWND h = G.main_hwnd; if (v.size() < 5 || !h) return 0; RECT r{atoi(v[0].c_str()), atoi(v[1].c_str()), atoi(v[2].c_str()), atoi(v[3].c_str())}; if (r.right - r.left < 400 || r.bottom - r.top < 300 || !MonitorFromRect(&r, MONITOR_DEFAULTTONULL)) return 0; WINDOWPLACEMENT w; w.length = sizeof w; GetWindowPlacement(h, &w); w.rcNormalPosition = r; bool vis = IsWindowVisible(h); w.showCmd = !vis ? SW_HIDE : v[4] == "1" ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL; SetWindowPlacement(h, &w); return 1; }
    if (c == "log") { logf("app: %s", at(1).c_str()); return 1; }
    return 0;
}
// Returns the length written, or the needed length when `cap` is too small.
API uint64_t bc_query(const uint8_t *p, size_t n, uint8_t *out, size_t cap) {
    std::string q = arg(p, n), r;
    if (q == "state") {
        std::string msg, src, en, heard, dir; double sec; size_t bytes; { std::lock_guard<std::mutex> l(G.mu); msg = G.message; src = G.source_name; en = G.encoder_name; heard = G.voice_heard; dir = G.cfg.s("dir"); sec = (double)G.ring.span() / TPS; bytes = G.ring.bytes; }
        ULARGE_INTEGER fr{}, to{}; std::wstring w = wide(dir); while (!w.empty() && !GetDiskFreeSpaceExW(w.c_str(), &fr, &to, 0)) { size_t s = w.find_last_of(L'\\'); if (s == std::wstring::npos || s < 3) { w = w.substr(0, 3); GetDiskFreeSpaceExW(w.c_str(), &fr, &to, 0); break; } w.resize(s); }
        fr.QuadPart = free_bytes(cfg_copy(), fr.QuadPart); HWND h = G.main_hwnd; bool vis = h && IsWindowVisible(h) && !IsIconic(h);
        r = fmt("{\"status\":%d,\"message\":\"%s\",\"source\":\"%s\",\"encoder\":\"%s\",\"src_w\":%d,\"src_h\":%d,\"out_w\":%d,\"out_h\":%d,\"fps\":%d,\"cap_fps10\":%d,\"enc_fps10\":%d,\"dropped\":%d,\"enc_lat_us\":%d,\"save_ms\":%d,\"saving\":%d,\"kbps\":%d,\"buf_ms\":%d,\"buf_kb\":%d,",
            (int)G.status, jesc(msg).c_str(), jesc(src).c_str(), jesc(en).c_str(), (int)G.src_w, (int)G.src_h, (int)G.out_w, (int)G.out_h, (int)G.fps, (int)G.cap_fps10, (int)G.enc_fps10, (int)G.dropped, (int)G.enc_lat_us, (int)G.save_ms, (int)G.saving, (int)G.kbps, (int)(sec * 1000), (int)(bytes >> 10));
        r += fmt("\"cpu10\":%d,\"gpu10\":%d,\"ram10\":%d,\"spool_kb\":%d,\"sys_ram_mb\":%d,\"sys_level\":%d,\"mic_level\":%d,\"sys_ok\":%d,\"mic_ok\":%d,\"voice_state\":%d,\"voice_heard\":\"%s\",\"voice_conf\":%d,\"hk_err\":%d,\"free_mb\":%lld,\"total_mb\":%lld,\"visible\":%s,\"list_rev\":%d}",
            (int)G.cpu10, (int)G.gpu10, (int)G.ram10, (int)(spool_bytes() >> 10), (int)G.sys_ram_mb, (int)G.sys_level, (int)G.mic_level, (int)G.sys_ok, (int)G.mic_ok, (int)G.voice_state, jesc(heard).c_str(), (int)G.voice_conf, (int)G.hk_err, (long long)(fr.QuadPart >> 20), (long long)(to.QuadPart >> 20), vis ? "true" : "false", (int)list_rev);
        r.pop_back(); r += fmt(",\"sys_light\":%s,\"sys_hc\":%s,\"sys_calm\":%s,\"ovl_ms\":%d,\"ovl_excluded\":%s,\"sounds\":%d}", G.sys_light ? "true" : "false", G.sys_hc ? "true" : "false", G.sys_calm ? "true" : "false", (int)G.ovl_ms, G.ovl_excluded ? "true" : "false", (int)G.sounds_played);

    } else if (q == "events") { std::lock_guard<std::mutex> l(G.mu); for (auto &e : G.events) r += e + "\n"; if (r.size() <= cap) G.events.clear(); }
    else if (q == "clips") r = lib_json(); else if (q == "player") r = player_json(); else if (q == "placement") r = placement(); else if (q == "key") r = take_hotkey_capture();
    else if (q == "sources" || q == "mics" || q == "encoders") { std::lock_guard<std::mutex> l(list_mu); r = q == "sources" ? sources : q == "mics" ? mics : encoders; }
    else if (q == "videos") { LPWSTR s = 0; if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, 0, 0, &s))) { r = utf8(s); CoTaskMemFree(s); } }
    else if (q == "appdata") { LPWSTR s = 0; if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, 0, &s))) { r = utf8(s); CoTaskMemFree(s); } }
    else if (q == "exe_dir") { wchar_t b[MAX_PATH]; GetModuleFileNameW(0, b, MAX_PATH); std::wstring w = b; r = utf8(w.substr(0, w.find_last_of(L'\\'))); }
    else if (q == "exclusiontest") r = exclusion_selftest();
    else if (q.compare(0, 9, "voicetest") == 0) r = voice_selftest(q.size() > 10 ? q.substr(10) : "clip that");
    return give(r, out, cap);
}
API uint64_t bc_thumb(const uint8_t *p, size_t n, uint8_t *out, size_t cap) { return lib_thumb(arg(p, n), out, cap); }
API uint64_t bc_frame(uint8_t *out, size_t cap) { return player_frame(out, cap); }
API void bc_fatal(const uint8_t *p, size_t n) { MessageBoxW(0, wide(arg(p, n)).c_str(), L"BloodClip", MB_ICONERROR | MB_OK); }
BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID) { if (r == DLL_PROCESS_ATTACH) { g_inst = h; DisableThreadLibraryCalls(h); } return TRUE; }
