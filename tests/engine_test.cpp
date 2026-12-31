// Integration test for bloodcap.dll. Captures ONLY its own test-pattern window and ONLY its own audio.
// Pattern: top row encodes the frame counter in 16 black/white cells, a full-width bar flashes once a second with a beep.
// usage: engine_test.exe [quick|full|soak]   Results: out\report.txt and out\*.mp4 next to the exe.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_3.h>
#include <mmsystem.h>
#include <psapi.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <thread>
#include <vector>
#include "../engine/mp4.h"
extern "C" { int32_t bc_init(const uint8_t *, size_t, uint32_t); void bc_start(); void bc_shutdown(); int32_t bc_cmd(const uint8_t *, size_t); uint64_t bc_query(const uint8_t *, size_t, uint8_t *, size_t); uint64_t bc_thumb(const uint8_t *, size_t, uint8_t *, size_t); uint64_t bc_frame(uint8_t *, size_t); }
static int cmd(const std::string &s) { return bc_cmd((const uint8_t *)s.data(), s.size()); }
static std::string query(const std::string &q) { std::string b(1 << 20, 0); size_t n = bc_query((const uint8_t *)q.data(), q.size(), (uint8_t *)&b[0], b.size()); b.resize(std::min(n, b.size())); return b; }
static long num(const std::string &s, const char *k) { size_t i = s.find("\"" + std::string(k) + "\":"); return i == std::string::npos ? -999 : atol(s.c_str() + i + strlen(k) + 3); }
static std::string str(const std::string &s, const char *k) { std::string q = "\"" + std::string(k) + "\":\""; size_t i = s.find(q); if (i == std::string::npos) return ""; i += q.size(); return s.substr(i, s.find('"', i) - i); }
static std::string dir; static FILE *rep; static int passed, failed;
static void line(const char *f, ...) { va_list a; va_start(a, f); vfprintf(rep, f, a); va_end(a); fputc('\n', rep); fflush(rep); }
static void check(bool ok, const char *n, const std::string &d = "") { (ok ? passed : failed)++; line("%s  %s  %s", ok ? "PASS" : "FAIL", n, d.c_str()); }

#include "pattern.h"
static bool wait_for(std::function<bool()> f, int ms) { for (int i = 0; i < ms / 50; i++) { if (f()) return true; Sleep(50); } return f(); }
static void cfg(const std::string &s) { cmd("cfg\t" + s); }
static std::string wait_saved(int ms) { std::string got; wait_for([&] { std::string e = query("events"); size_t i = e.find("saved\t"); if (i == 0 || (i != std::string::npos && e[i - 1] == '\n')) got = e.substr(i + 6, e.find_first_of("\t\n", i + 6) - i - 6); else if ((i = e.find("save_failed\t")) != std::string::npos) got = "!" + e.substr(i + 12, e.find('\n', i) - i - 12); return !got.empty(); }, ms); return got; }
static void clip(const char *name, int W, int H, int fps, int height, int secs, const char *codec, const char *enc, int kbps) {
    want_w = W; want_h = H; rate = fps; Sleep(400); query("events");
    char b[512]; snprintf(b, sizeof b, "fps=%d\theight=%d\tseconds=%d\tcodec=%s\tencoder=%s\tkbps=%d", fps, height, secs, codec, enc, kbps); cfg("recording=0"); Sleep(300); cfg(b); cfg("recording=1");
    bool ok = wait_for([&] { std::string s = query("state"); return num(s, "status") == 2 && num(s, "buf_ms") >= secs * 1000 + 200; }, secs * 1000 + 15000);
    std::string s = query("state"); if (!ok) { check(false, name, "never filled: status " + std::to_string(num(s, "status")) + " " + str(s, "message") + " buf " + std::to_string(num(s, "buf_ms"))); return; }
    cmd("save"); std::string p = wait_saved(15000); s = query("state");
    if (p.empty() || p[0] == '!') { check(false, name, "save: " + p); return; }
    std::wstring w(p.begin(), p.end()), q(dir.begin(), dir.end()); q += L"\\out\\" + std::wstring(name, name + strlen(name)) + L".mp4"; DeleteFileW(q.c_str()); MoveFileW(w.c_str(), q.c_str());
    Probe pr; FILE *f = _wfopen(q.c_str(), L"rb"); bool good = f && probe_mp4(f, pr); if (f) fclose(f);
    snprintf(b, sizeof b, "%.2fs %dx%d %.1ffps %s | %s | capture %.1f encoded %.1f dropped %ld enc %.2fms save %ldms cpu %.1f%% gpu %.1f%% ram %ldMB buf %ldMB %ldkbps", pr.dur, pr.w, pr.h, pr.fps, pr.codec.c_str(), str(s, "encoder").c_str(), num(s, "cap_fps10") / 10.0, num(s, "enc_fps10") / 10.0, num(s, "dropped"), num(s, "enc_lat_us") / 1000.0, num(s, "save_ms"), num(s, "cpu10") / 10.0, num(s, "gpu10") / 10.0, num(s, "ram10") / 10, num(s, "buf_kb") >> 10, num(s, "kbps"));
    check(good && std::fabs(pr.dur - secs) < 0.05 && pr.h == std::min(height, H) && std::fabs(pr.fps - fps) < 0.6, name, b);
}
static std::string self;
#include "extra.h"
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR args, int) {
    char e[MAX_PATH]; GetModuleFileNameA(0, e, MAX_PATH); dir = e; dir.resize(dir.find_last_of('\\')); std::string mode = args && *args ? args : "full"; if (std::string(e).find("soak") != std::string::npos) mode = "soak"; if (std::string(e).find("extra") != std::string::npos) mode = "extra"; if (std::string(e).find("restarts") != std::string::npos) mode = "restarts"; self = std::string(e).substr(dir.size() + 1); SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CreateDirectoryA((dir + "\\out").c_str(), 0); rep = fopen((dir + "\\out\\report" + (mode == "soak" ? "-soak" : mode == "extra" ? "-extra" : mode == "restarts" ? "-restarts" : "") + ".txt").c_str(), "wb"); line("mode %s", mode.c_str());
    if (mode != "soak") { WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA((dir + "\\out\\raw\\*.mp4").c_str(), &fd); if (h != INVALID_HANDLE_VALUE) { do DeleteFileA((dir + "\\out\\raw\\" + fd.cFileName).c_str()); while (FindNextFileA(h, &fd)); FindClose(h); } }
    std::string dd = dir + "\\data"; bc_init((const uint8_t *)dd.data(), dd.size(), 1);
    cfg("allow_self=1\tnotify=0\tnotify_sound=0\tclose_to_tray=0\tmic=0\tsys_audio=1\tcursor=0\tdir=" + dir + "\\out\\raw\taudio_pid=" + std::to_string(GetCurrentProcessId()) + "\tsource=window:" + std::string(e).substr(dir.size() + 1) + "|BloodClip test pattern\tphrases=clip that|save clip|blood clip");
    std::thread pt(pattern_thread); wait_for([] { return hw != nullptr; }, 5000); cfg("recording=1\tseconds=5"); bc_start();
    cmd("lists"); wait_for([] { return num(query("state"), "list_rev") > 0; }, 8000); line("encoders %s", query("encoders").c_str()); line("mics found: %s", query("mics").size() > 4 ? "yes" : "no");
    if (mode == "extra") { extra(); }
    else if (mode == "restarts") { // does anything pile up when capture starts again and again?
        for (int i = 0; i <= 96; i++) { if (i % 8 == 0) { PROCESS_MEMORY_COUNTERS m{}; GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m); DWORD h = 0; GetProcessHandleCount(GetCurrentProcess(), &h); line("after %d restarts: private bytes %.1f MB, %lu handles", i, m.PagefileUsage / 1048576.0, h); } cfg(i & 1 ? "cursor=1" : "cursor=0"); Sleep(1200); }
        for (int i = 0; i < 6; i++) { cfg("recording=0"); Sleep(500); cfg("recording=1"); Sleep(1200); } bool on = filled(5200); cmd("save"); std::string f = on ? wait_saved(5000) : ""; line("clip after restarts and pauses: %s", f.empty() ? "none" : f.c_str());
    }
    else if (mode == "soak") {
        cfg("fps=60\theight=1080\tseconds=600\tkbps=12000"); size_t r0 = 0; bool ok = true;
        for (int i = 0; i < 640 && ok; i++) { Sleep(1000); std::string s = query("state"); if (i % 60 == 30 || i == 5) line("t=%d ram %ld buf %ldMB %.0fs dropped %ld cap %.1f cpu %.1f gpu %.1f", i, num(s, "ram10") / 10, num(s, "buf_kb") >> 10, num(s, "buf_ms") / 1000.0, num(s, "dropped"), num(s, "cap_fps10") / 10.0, num(s, "cpu10") / 10.0, num(s, "gpu10") / 10.0); if (num(s, "buf_ms") >= 600500) break; } (void)r0;
cmd("save"); std::string p = wait_saved(60000); std::string s = query("state"); Probe pr; FILE *f = p.empty() || p[0] == '!' ? 0 : fopen(p.c_str(), "rb"); bool good = f && probe_mp4(f, pr); if (f) fclose(f);
        check(good && std::fabs(pr.dur - 600) < 0.05, "ten_minute_replay", std::to_string(pr.dur) + "s, saved in " + std::to_string(num(s, "save_ms")) + "ms, still recording: " + std::to_string(num(s, "status") == 2)); MoveFileExA(p.c_str(), (dir + "\\out\\ten_minutes.mp4").c_str(), MOVEFILE_REPLACE_EXISTING);
    } else {
        clip("h264_1080p60_15s", 1920, 1080, 60, 1080, 15, "h264", "auto", 12000);
        clip("h264_440p30", 1920, 1080, 30, 440, 5, "h264", "auto", 2500);
        clip("h264_1080p120", 1920, 1080, 120, 1080, 5, "h264", "auto", 20000);
        clip("h264_720p45", 1920, 1080, 45, 720, 5, "h264", "auto", 6000);
        clip("noupscale_720_to_1080", 1280, 720, 60, 1080, 5, "h264", "auto", 8000);
        clip("software_720p30", 1920, 1080, 30, 720, 5, "h264", "software", 5000);
        clip("h264_2160p60", 3840, 2160, 60, 2160, 5, "h264", "auto", 45000);
        clip("hevc_1080p60", 1920, 1080, 60, 1080, 5, "hevc", "auto", 9000);
        clip("av1_1080p60", 1920, 1080, 60, 1080, 5, "av1", "auto", 8000);
        clip("hevc_2160p120", 3840, 2160, 120, 2160, 5, "hevc", "auto", 60000);
        // consecutive requests while recording continues
        clip("consecutive_base", 1920, 1080, 60, 1080, 5, "h264", "auto", 12000); int got = 0; Sleep(600); for (int i = 0; i < 3; i++) { cmd("save"); Sleep(700); } for (int i = 0; i < 3; i++) { std::string p = wait_saved(5000); if (!p.empty() && p[0] != '!') got++; }
        // wait_saved drains the event queue, so also count files
        { WIN32_FIND_DATAA fd; int n = 0; HANDLE h = FindFirstFileA((dir + "\\out\\raw\\*.mp4").c_str(), &fd); if (h != INVALID_HANDLE_VALUE) { do n++; while (FindNextFileA(h, &fd)); FindClose(h); } check(n >= 3, "consecutive_saves", std::to_string(n) + " of 3 files"); }
        // global hotkey, using an unusual chord
        cfg("hk_save=" + std::to_string((7 << 8) | VK_F11)); Sleep(700); query("events"); bool own = chord(); std::string hp = wait_saved(5000); check(own && !hp.empty() && hp[0] != '!', "global_hotkey", num(query("state"), "hk_err") ? "registration error" : ""); cfg("hk_save=0");
        // buffer warm-up: an early save yields what exists
        cfg("recording=0"); Sleep(500); cmd("save"); std::string pz = wait_saved(1500); check(!pz.empty() && pz[0] == '!', "save_while_paused_refused", pz); cfg("seconds=60"); cfg("recording=1"); wait_for([] { return num(query("state"), "buf_ms") > 2500; }, 8000); cmd("save"); std::string wp = wait_saved(4000); { Probe q; FILE *f = wp.empty() ? 0 : fopen(wp.c_str(), "rb"); bool k = f && probe_mp4(f, q); if (f) fclose(f); check(k && q.dur > 1.5 && q.dur < 6, "warmup_partial_clip", std::to_string(q.dur) + "s"); }
        // source closes and returns
        open_ = false; bool gone = wait_for([] { return num(query("state"), "status") == 4; }, 8000); check(gone, "source_closed_detected", str(query("state"), "message")); open_ = true; check(wait_for([] { return num(query("state"), "status") == 2; }, 12000), "source_recovered");
        // source resolution change mid-recording keeps the buffer
        long before = num(query("state"), "buf_ms"); Sleep(2500); want_w = 1280; want_h = 720; Sleep(3500); std::string rs = query("state"); check(num(rs, "status") == 2 && num(rs, "buf_ms") >= 3000, "resize_recovery", "buf " + std::to_string(before) + " -> " + std::to_string(num(rs, "buf_ms")) + " src " + std::to_string(num(rs, "src_w")));
        // unwritable folder
        cfg(std::string("dir=Q:\\nope")); cmd("save"); std::string bad = wait_saved(4000); check(!bad.empty() && bad[0] == '!', "bad_folder_reported", bad); cfg("dir=" + dir + "\\out\\raw");
        // thumbnails + playback of a saved clip
        { std::string p = dir + "\\out\\h264_1080p60_15s.mp4"; std::vector<uint8_t> px(3840 * 2160 * 4); uint64_t r = 0; wait_for([&] { r = bc_thumb((const uint8_t *)p.data(), p.size(), px.data(), px.size()); return r != 0; }, 8000); check(r > 1, "thumbnail", std::to_string(r >> 32) + "x" + std::to_string(r & 0xffffffff));
          cmd("player\tvol\t0"); cmd("player\topen\t" + p); int fr = 0; DWORD t0 = GetTickCount(); while (GetTickCount() - t0 < 4000) { if (bc_frame(px.data(), px.size())) fr++; Sleep(5); } std::string s = query("player"); check(fr > 150 && num(s, "pos_ms") > 2500, "playback", std::to_string(fr) + " frames in 4s, pos " + std::to_string(num(s, "pos_ms")) + " " + str(s, "error"));
          cmd("player\tpause"); cmd("player\tseek\t10000"); Sleep(700); s = query("player"); check(std::labs(num(s, "pos_ms") - 10000) < 150 && bc_frame(px.data(), px.size()), "seek_paused", s); cmd("player\tclose"); }
        for (const char *p : {"clip that", "save clip", "blood clip"}) { std::string r = query("voicetest " + std::string(p)); check(r.compare(0, strlen(p), p) == 0 && atof(r.c_str() + strlen(p) + 1) >= 0.7, "voice", std::string(p) + " -> " + r); }
        for (const char *p : {"what time is it", "nice shot over there"}) { std::string r = query("voicetest " + std::string(p)); size_t b = r.find('|'); check(r == "none" || (b != std::string::npos && atof(r.c_str() + b + 1) < 0.7), "voice_rejects", std::string(p) + " -> " + r); }
        // memory stability across restarts
        PROCESS_MEMORY_COUNTERS m0{}, m1{}; cfg("seconds=5"); for (int i = 0; i < 3; i++) { cfg("fps=30"); Sleep(1500); cfg("fps=60"); Sleep(1500); } GetProcessMemoryInfo(GetCurrentProcess(), &m0, sizeof m0); for (int i = 0; i < 8; i++) { cfg("cursor=1"); Sleep(1500); cfg("cursor=0"); Sleep(1500); } GetProcessMemoryInfo(GetCurrentProcess(), &m1, sizeof m1); long g = ((long)(m1.PagefileUsage >> 10) - (long)(m0.PagefileUsage >> 10)) / 1024; check(g < 10, "memory_after_restarts", std::to_string(g) + " MB growth over 16 pipeline restarts");
    }
    DWORD t = GetTickCount(); bc_shutdown(); check(GetTickCount() - t < 5000, "shutdown", std::to_string(GetTickCount() - t) + "ms"); alive = false; pt.join();
    line("DONE passed %d failed %d", passed, failed); fclose(rep); return failed;
}
