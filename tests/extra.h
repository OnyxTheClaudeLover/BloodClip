// Second half of the engine test: whole-display capture, overlay behaviour, storage, sleep, microphone and encoder fallback.
// The display is covered by our own full screen window first, so nothing private can be in the footage.
#pragma once
#include <shellapi.h>
#include <dwmapi.h>
static std::atomic<HWND> fw{nullptr}; static std::atomic<int> f_keys{0}, f_clicks{0}, f_lost{0}; static std::atomic<bool> f_run{false};
static LRESULT CALLBACK fproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_KEYDOWN && w == 'K') f_keys++; if (m == WM_LBUTTONDOWN) f_clicks++; if (m == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE) f_lost++; if (m == WM_SETCURSOR) { SetCursor(LoadCursorW(0, (LPCWSTR)IDC_ARROW)); return TRUE; }
    if (m == WM_PAINT) { PAINTSTRUCT p; HDC d = BeginPaint(h, &p); RECT r; GetClientRect(h, &r); HBRUSH g = CreateSolidBrush(RGB(20, 90, 60)), w2 = CreateSolidBrush(RGB(230, 230, 230)); int x = GetTickCount() / 4 % (r.right - 200), y = r.bottom * 3 / 4; RECT a{x, y, x + 200, y + 60}, up{0, 0, r.right, y}, dn{0, y + 60, r.right, r.bottom}, le{0, y, x, y + 60}, ri{x + 200, y, r.right, y + 60}; for (RECT *q : {&up, &dn, &le, &ri}) FillRect(d, q, g); FillRect(d, &a, w2); DeleteObject(g); DeleteObject(w2); EndPaint(h, &p); return 0; }
    return DefWindowProcW(h, m, w, l);
}
static void full_thread() {
    WNDCLASSW c{}; c.lpfnWndProc = fproc; c.hInstance = GetModuleHandleW(0); c.lpszClassName = L"BcFull"; RegisterClassW(&c); int W = GetSystemMetrics(SM_CXSCREEN), H = GetSystemMetrics(SM_CYSCREEN);
    HWND h = CreateWindowExW(WS_EX_TOPMOST, L"BcFull", L"BloodClip full screen test", WS_POPUP | WS_VISIBLE, 0, 0, W, H, 0, 0, c.hInstance, 0);
    { DWORD t = GetWindowThreadProcessId(GetForegroundWindow(), 0), me = GetCurrentThreadId(); AttachThreadInput(me, t, TRUE); SetForegroundWindow(h); SetFocus(h); AttachThreadInput(me, t, FALSE); } fw = h;
    while (f_run) { MSG m; while (PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); } InvalidateRect(h, 0, FALSE); Sleep(12); } fw = nullptr; DestroyWindow(h);
}
static void tap(WORD v) { INPUT i[2]{}; i[0].type = i[1].type = INPUT_KEYBOARD; i[0].ki.wVk = i[1].ki.wVk = v; i[1].ki.dwFlags = KEYEVENTF_KEYUP; SendInput(2, i, sizeof(INPUT)); }
// The save hotkey without touching the keyboard: another program must be refused the key, then Windows' own message is delivered.
static bool chord() { if (RegisterHotKey(0, 99, 7 | MOD_NOREPEAT, VK_F11)) { UnregisterHotKey(0, 99); return false; } PostMessageW(FindWindowW(L"BloodClipMsg", 0), WM_HOTKEY, 1, MAKELPARAM(7, VK_F11)); return true; }
// True while nothing but our own window (and our overlay) is in front of the primary display.
static bool covered() {
    if (GetForegroundWindow() != fw) return false; RECT s{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)}, r, x;
    for (HWND h = GetTopWindow(0); h && h != fw; h = GetWindow(h, GW_HWNDNEXT)) { int cl = 0; wchar_t c[64] = L""; GetClassNameW(h, c, 64); if (!IsWindowVisible(h) || !wcscmp(c, L"BloodClipOverlay") || (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cl, sizeof cl)) && cl)) continue; GetWindowRect(h, &r); if (IntersectRect(&x, &r, &s) && x.right - x.left > 2 && x.bottom - x.top > 2) return false; }
    return true;
}
static HWND ovl() { return FindWindowW(L"BloodClipOverlay", 0); }
static std::string engine_log() { std::string o; if (FILE *f = fopen((dir + "\\data\\bloodclip.log").c_str(), "rb")) { char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f))) o.append(b, n); fclose(f); } return o; }
static size_t logged(const char *k) { std::string s = engine_log(); size_t n = 0, i = 0; while ((i = s.find(k, i)) != std::string::npos) { n++; i++; } return n; }
static bool keep(const std::string &p, const char *name) { return !p.empty() && p[0] != '!' && MoveFileExW(std::wstring(p.begin(), p.end()).c_str(), (std::wstring(dir.begin(), dir.end()) + L"\\out\\" + std::wstring(name, name + strlen(name)) + L".mp4").c_str(), MOVEFILE_REPLACE_EXISTING); }
static int parts() { WIN32_FIND_DATAA fd; int n = 0; HANDLE h = FindFirstFileA((dir + "\\out\\raw\\*.part").c_str(), &fd); if (h != INVALID_HANDLE_VALUE) { do n++; while (FindNextFileA(h, &fd)); FindClose(h); } return n; }
static bool filled(int ms) { return wait_for([&] { std::string s = query("state"); return num(s, "status") == 2 && num(s, "buf_ms") >= ms; }, ms + 12000); }

static std::vector<std::wstring> files(const wchar_t *sub, const wchar_t *mask) { std::vector<std::wstring> v; std::wstring d = std::wstring(dir.begin(), dir.end()) + sub; WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((d + mask).c_str(), &fd); if (h != INVALID_HANDLE_VALUE) { do v.push_back(d + fd.cFileName); while (FindNextFileW(h, &fd)); FindClose(h); } return v; }

static void full(const char *base) {
    // ---- whole display, the default source
    POINT home; GetCursorPos(&home); auto drop = [&] { cfg("recording=0"); for (auto &f : files(L"\\out\\", L"full_*.mp4")) DeleteFileW(f.c_str()); for (auto &f : files(L"\\out\\raw\\", L"*.mp4")) DeleteFileW(f.c_str()); line("BLOCKED full display section stopped: another window came to the front, its clips were deleted"); };
    cfg("source=" + std::string(base)); cfg("recording=1"); bool ok = filled(3000); std::string s = query("state"); int SW = GetSystemMetrics(SM_CXSCREEN), SH = GetSystemMetrics(SM_CYSCREEN);
    { DEVMODEW dm{}; dm.dmSize = sizeof dm; EnumDisplaySettingsW(0, ENUM_CURRENT_SETTINGS, &dm); check(ok && num(s, "src_w") == (long)dm.dmPelsWidth && num(s, "src_h") == (long)dm.dmPelsHeight, "full_display_source", str(s, "source") + " " + std::to_string(num(s, "src_w")) + "x" + std::to_string(num(s, "src_h")) + ", encoder " + str(s, "encoder")); }
    HWND fg = GetForegroundWindow(); line("info  foreground is the test window: %s", fg == fw ? "yes" : "no");
    cmd("save"); std::string p = wait_saved(5000); check(!p.empty() && p[0] != '!', "full_display_save", p.empty() ? "nothing" : p.substr(p.rfind('\\') + 1)); keep(p, "full_before");
    if (!covered()) return drop();
    // ---- the overlay must not disturb anything
    HWND o = ovl(); bool vis = wait_for([&] { return IsWindowVisible(o) != 0; }, 1500); int changes = 0, focus_moves = 0; RECT r{}; GetWindowRect(o, &r); GUITHREADINFO gi{sizeof gi}; GetGUIThreadInfo(0, &gi); HWND foc = gi.hwndFocus; int lost0 = f_lost, k0 = f_keys, c0 = f_clicks; DWORD shown_at = GetTickCount(), hidden = 0;
    Sleep(260); GetWindowRect(o, &r); if (!covered()) return drop(); { INPUT m{}; m.type = INPUT_MOUSE; SetCursorPos((r.left + r.right) / 2, (r.top + r.bottom) / 2); Sleep(30); m.mi.dwFlags = MOUSEEVENTF_LEFTDOWN; SendInput(1, &m, sizeof m); m.mi.dwFlags = MOUSEEVENTF_LEFTUP; SendInput(1, &m, sizeof m); } for (int i = 0; i < 5 && GetForegroundWindow() == fw; i++) { tap('K'); Sleep(20); }
    for (int i = 0; i < 380; i++) { if (GetForegroundWindow() != fg) changes++; gi.cbSize = sizeof gi; GetGUIThreadInfo(0, &gi); if (gi.hwndFocus != foc) focus_moves++; if (!hidden && !IsWindowVisible(o)) hidden = GetTickCount(); Sleep(10); }
    LONG ex = GetWindowLongW(o, GWL_EXSTYLE); check(vis && changes == 0 && focus_moves == 0 && f_lost == lost0, "overlay_keeps_foreground_and_focus", std::to_string(changes) + " foreground changes in 380 samples"); check(f_keys - k0 == 5, "overlay_keyboard_uninterrupted", std::to_string(f_keys - k0) + " of 5 keys"); check(f_clicks - c0 == 1, "overlay_click_passes_through", std::to_string(f_clicks - c0) + " of 1 click");
    check((ex & WS_EX_TOOLWINDOW) && (ex & WS_EX_NOACTIVATE) && (ex & WS_EX_TRANSPARENT) && (ex & WS_EX_TOPMOST) && !(ex & WS_EX_APPWINDOW), "overlay_not_in_taskbar_or_alt_tab", "tool window, no activate, transparent, topmost");
    { MONITORINFO mi{}; mi.cbSize = sizeof mi; GetMonitorInfoW(MonitorFromWindow(fw, MONITOR_DEFAULTTOPRIMARY), &mi); UINT dpi = GetDpiForWindow(fw); double k = dpi / 96.0; int pad = (int)(14 * k), right = mi.rcWork.right - (r.right - pad), top = r.top + pad - mi.rcWork.top, w = r.right - r.left - 2 * pad, h = r.bottom - r.top - 2 * pad; char b[200]; snprintf(b, sizeof b, "card %dx%d at %.0f%% scale, %d px from right, %d px from top", w, h, k * 100, right, top); check(std::abs(right - 22 * k) <= 3 && std::abs(top - 22 * k) <= 3 && w >= 198 * k && w <= 262 * k && h >= 46 * k && h <= 58 * k, "overlay_top_right_size", b); }
    check(hidden && hidden - shown_at > 2200 && hidden - shown_at < 3400, "overlay_duration", std::to_string(hidden - shown_at) + " ms"); line("info  overlay latency %ld ms after the file was final, save %ld ms", num(query("state"), "ovl_ms"), num(query("state"), "save_ms")); check(num(query("state"), "ovl_ms") < 100, "overlay_latency", std::to_string(num(query("state"), "ovl_ms")) + " ms");
    SetCursorPos(home.x, home.y); cmd("save"); p = wait_saved(5000); check(keep(p, "full_overlay"), "second_save_covers_overlay_period"); Sleep(3300);
    if (!covered()) return drop();
    { size_t n0 = logged("clips saved"); for (int i = 0; i < 3; i++) { cmd("save"); Sleep(620); } Sleep(500); check(logged("clips saved") > n0 && logged("\"3 clips saved") > 0, "consecutive_overlays_combine", "one card reading \"3 clips saved\""); for (int i = 0; i < 3; i++) wait_saved(300); Sleep(3200); }
    { cfg("reduced_motion=1"); int moved = 0; RECT a{}, b; cmd("toast\ttest\tClip saved"); wait_for([&] { return IsWindowVisible(o) != 0; }, 1000); GetWindowRect(o, &a); for (int i = 0; i < 40; i++) { GetWindowRect(o, &b); if (b.left != a.left) moved++; Sleep(8); } check(moved == 0, "overlay_reduced_motion", "no movement"); cfg("reduced_motion=0"); Sleep(3000); }
    { cfg("ovl_size=150"); cmd("toast\ttest\tClip saved"); Sleep(600); RECT b; GetWindowRect(o, &b); check(b.bottom - b.top > (r.bottom - r.top) * 13 / 10, "overlay_size_setting", std::to_string(b.bottom - b.top) + " vs " + std::to_string(r.bottom - r.top) + " px"); cfg("ovl_size=100"); Sleep(2600); }
    { cfg("notify=0"); cmd("toast\tinfo\tx"); Sleep(400); check(!IsWindowVisible(o), "overlay_can_be_disabled"); cfg("notify=1"); }
    { struct M { std::vector<std::pair<std::string, RECT>> v; } ms; EnumDisplayMonitors(0, 0, [](HMONITOR m, HDC, LPRECT, LPARAM l) -> BOOL { MONITORINFOEXA i; i.cbSize = sizeof i; GetMonitorInfoA(m, &i); ((M *)l)->v.push_back({i.szDevice, i.rcMonitor}); return TRUE; }, (LPARAM)&ms); int good = 0;
      for (auto &m : ms.v) { cfg("ovl_display=monitor:" + m.first); cmd("toast\ttest\tClip saved"); Sleep(500); RECT b; GetWindowRect(o, &b); if (b.left >= m.second.left && b.right <= m.second.right + 8 && b.top >= m.second.top - 20) good++; Sleep(2800); } line("info  displays connected: %d", (int)ms.v.size()); check(good == (int)ms.v.size(), "overlay_on_each_display", std::to_string(good) + " of " + std::to_string(ms.v.size())); cfg("ovl_display=capture"); }
    if (!covered()) return drop();
    // ---- cursor option
    SetCursorPos(SW / 2, SH / 2); cfg("cursor=1\tseconds=5"); Sleep(500); filled(2500); cmd("save"); keep(wait_saved(5000), "full_cursor_on"); cfg("cursor=0"); Sleep(500); filled(2500); cmd("save"); keep(wait_saved(5000), "full_cursor_off"); SetCursorPos(home.x, home.y);
    if (!covered()) return drop();
}

static void extra() {
    std::string pat = "source=window:" + self + "|BloodClip test pattern"; const char *base = "\tfps=60\theight=1080\tseconds=15\tcodec=h264\tencoder=auto\tkbps=12000\tnotify=1\tnotify_sound=0\tsnd_vol=20\tovl_ms=2500\tovl_size=100\tovl_opacity=94\tovl_anim=1\tovl_dur=1\tovl_display=capture\tcursor=0";
    std::vector<std::wstring> old = files(L"\\out\\", L"full_*.mp4"), raw = files(L"\\out\\raw\\", L"*.mp4"); for (auto &v : {old, raw}) for (auto &f : v) DeleteFileW(f.c_str()); // footage from earlier runs
    if (self.find("full") != std::string::npos) { // takes over the main screen for a minute, so only when asked for by name
        f_run = true; std::thread ft(full_thread); wait_for([] { return fw != nullptr; }, 3000); Sleep(600);
        if (covered()) full(base); else line("BLOCKED full display section: another window is in front, nothing was captured");
        f_run = false; ft.join();
    }
    std::string s; cfg(pat + base); cfg("recording=1"); cfg("seconds=5"); filled(3000);
    // ---- storage (simulated free space, no drive is filled)
    { cmd("save"); std::string good = wait_saved(5000); WIN32_FILE_ATTRIBUTE_DATA a{}, b{}; GetFileAttributesExA(good.c_str(), GetFileExInfoStandard, &a); cfg("test_free_mb=10"); Sleep(2300); check(logged("Storage low") > 0, "SIMULATED low_storage_warning"); cmd("save"); std::string bad = wait_saved(5000); GetFileAttributesExA(good.c_str(), GetFileExInfoStandard, &b);
      check(!bad.empty() && bad[0] == '!' && bad.find("free space") != std::string::npos, "SIMULATED full_drive_save_refused", bad); check(logged("overlay \"Clip failed \xC2\xB7 Storage full\"") > 0, "SIMULATED full_drive_overlay_says_so"); check(a.nFileSizeLow && a.nFileSizeLow == b.nFileSizeLow && parts() == 0, "SIMULATED existing_clips_untouched_no_leftovers"); check(num(query("state"), "status") == 2, "SIMULATED recording_continues_when_full"); cfg("test_free_mb="); Sleep(200); cmd("save"); std::string again = wait_saved(5000); check(!again.empty() && again[0] != '!', "SIMULATED saves_again_after_space_returns"); }
    // ---- sleep and resume (lifecycle messages, the PC is not put to sleep)
    { HWND m = FindWindowW(L"BloodClipMsg", 0); cfg("hk_save=" + std::to_string(7 << 8 | VK_F11)); Sleep(300); SendMessageW(m, WM_POWERBROADCAST, PBT_APMSUSPEND, 0); Sleep(300); SendMessageW(m, WM_POWERBROADCAST, PBT_APMRESUMEAUTOMATIC, 0); long b0 = num(query("state"), "buf_ms"); bool rec = wait_for([] { std::string s = query("state"); return num(s, "status") == 2 && num(s, "buf_ms") > 2500; }, 15000); s = query("state"); check(b0 < 1500 && rec, "SIMULATED resume_restarts_capture_and_encoder", "buffer " + std::to_string(b0) + " ms at resume, " + str(s, "encoder")); check(num(s, "sys_ok") > 0, "SIMULATED resume_audio_back");
      query("events"); { HWND w = GetForegroundWindow(); DWORD id = 0; GetWindowThreadProcessId(w, &id); wchar_t b[MAX_PATH] = L"?"; DWORD n = MAX_PATH; HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, id); if (h) { QueryFullProcessImageNameW(h, 0, b, &n); CloseHandle(h); } line("info  foreground program while the hotkey is pressed: %ls, hk_err %ld", wcsrchr(b, '\\') ? wcsrchr(b, '\\') + 1 : b, num(query("state"), "hk_err")); }
      bool own = chord(); std::string q = wait_saved(5000); Probe pr; FILE *f = q.empty() || q[0] == '!' ? 0 : fopen(q.c_str(), "rb"); bool g = f && probe_mp4(f, pr); if (f) fclose(f); check(own && g && pr.dur > 2, "SIMULATED resume_hotkey_and_clip_ok", std::to_string(pr.dur) + " s"); keep(q, "after_resume");
      NOTIFYICONIDENTIFIER ni{}; ni.cbSize = sizeof ni; ni.hWnd = m; ni.uID = 1; RECT tr; check(SUCCEEDED(Shell_NotifyIconGetRect(&ni, &tr)), "SIMULATED resume_tray_icon_present"); }
    // ---- microphone (simulated input, no device is opened)
    { cfg("test_mic_hz=700\tmic=1\tmic_vol=100\tsys_audio=0"); Sleep(5600); s = query("state"); check(num(s, "mic_ok") == 1 && num(s, "mic_level") > 0, "SIMULATED microphone_level"); cmd("save"); keep(wait_saved(5000), "mic_on"); cfg("mic_vol=50"); Sleep(5600); cmd("save"); keep(wait_saved(5000), "mic_half"); cfg("mic=0"); Sleep(5600); cfg("sys_audio=1"); Sleep(300); cmd("save"); keep(wait_saved(5000), "mic_muted"); cfg("test_mic_hz=\tmic_vol=100"); line("info  microphones listed: %d", (int)[] { std::string m = query("mics"); size_t n = 0, i = 0; while ((i = m.find("\"id\"", i)) != std::string::npos) { n++; i++; } return n; }()); }
    // ---- encoder choice on hardware that is not here
    for (const char *k : {"nvenc", "qsv", "amf"}) { cfg("encoder=" + std::string(k)); Sleep(700); bool on = filled(1200); s = query("state"); std::string all = query("encoders"); bool have = all.find("\"kind\":\"" + std::string(k) + "\"") != std::string::npos; std::string e = str(s, "encoder"); bool soft = e.find("software") != std::string::npos; check(on && soft == !have, (std::string(have ? "" : "SIMULATED ") + "encoder_" + k).c_str(), have ? "uses " + e : "not on this PC, falls back to " + e); }
    cfg("encoder=auto\tcodec=av1"); Sleep(3000); s = query("state"); if (query("encoders").find("\"codec\":\"av1\",\"kind\":\"amf\"") == std::string::npos) check(num(s, "status") == 5 && str(s, "message").size() > 20, "unsupported_codec_explained", str(s, "message")); cfg("codec=h264"); check(filled(1500), "recovers_after_unsupported_codec");
    { std::string e = query("exclusiontest"); double in = -1, exl = -1; sscanf(e.c_str(), "include=%lf exclude=%lf", &in, &exl); check(in > 0.0002 && exl >= 0 && exl < in / 50, "own_sounds_left_out_of_clips", e); }
    { std::string bad; for (const char *ev : {"saved", "failed", "started", "paused", "mic"}) if (!cmd("sound\t" + std::string(ev) + "\tpreview")) bad += std::string(ev) + " "; else Sleep(420); check(bad.empty(), "all_five_sounds_play", bad); } cfg("notify_sound=1"); long n0 = num(query("state"), "sounds"); cmd("sound\tsaved"); cmd("sound\tsaved"); cmd("sound\tsaved"); check(num(query("state"), "sounds") == n0 + 1, "rapid_sounds_debounced", "3 triggers, 1 sound"); cfg("notify_sound=0");
}
