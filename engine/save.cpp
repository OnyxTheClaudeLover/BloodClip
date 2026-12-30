// Clip saving: requests are timestamped immediately, muxed on a worker, written to a temp file, then renamed.
#include "core.h"
#include <shlobj.h>

struct Job { int64_t at; std::string game; };
static std::mutex jm; static std::condition_variable jc; static std::vector<Job> jobs;

static std::string clean_name(std::string s) {
    std::string o; for (unsigned char c : s) { if (c < 32 || strchr("<>:\"/\\|?*.", c)) c = ' '; o += (char)c; }
    while (!o.empty() && o.back() == ' ') o.pop_back(); while (!o.empty() && o[0] == ' ') o.erase(0, 1);
    std::wstring w = wide(o); if (w.size() > 60) w.resize(60);
    return w.empty() ? "Clip" : utf8(w);
}
void request_save(const char *why) {
    int64_t t = now100() - G.epoch;
    static std::atomic<int64_t> last{-TPS}; if (t - last < TPS * 4 / 10) return; last = t; // trigger debounce
    logf("save requested by %s", why);
    if (G.status == ST_PAUSED || G.status == ST_OFF) { toast("error", "Clip failed \xC2\xB7 Recording paused"); play_sound("failed"); push_event("save_failed\tRecording is paused."); return; }
    { std::lock_guard<std::mutex> l(jm); if (jobs.size() >= 8) { toast("warn", "Still saving earlier clips"); return; } jobs.push_back({t, foreground_game()}); G.saving++; }
    jc.notify_one();
}
static void run(const Job &j) {
    // Wait (briefly) for the encoder and mixer to catch up with the moment of the request.
    bool audio; { Config c = cfg_copy(); audio = c.i("sys_audio", 1) || c.i("mic"); }
    for (int i = 0; i < 60; i++) {
        { std::lock_guard<std::mutex> l(G.mu); int64_t f = TPS / std::max(1, G.desc.fps);
          if (!G.ring.v.empty() && G.ring.v.back().pts + 2 * f >= j.at && (!audio || G.ring.a.empty() || G.ring.a.back().pts + TPS / 40 >= j.at)) break; }
        Sleep(10);
    }
    std::vector<Packet> v, a; VideoDesc d; std::string dir, src; int64_t start, end = j.at; int secs;
    {
        std::lock_guard<std::mutex> l(G.mu);
        secs = G.cfg.i("seconds", 60); dir = G.cfg.s("dir"); d = G.desc; src = G.source_name;
        if (!G.ring.v.empty()) end = std::min(end, G.ring.v.back().pts + TPS / std::max(1, d.fps));
        start = G.ring.snapshot(end - (int64_t)secs * TPS, end, v, a);
    }
    int64_t t0 = now100(); std::string err;
    auto fail = [&](const std::string &brief, const std::string &m) { logf("save failed: %s", m.c_str()); toast("error", "Clip failed \xC2\xB7 " + brief); play_sound("failed"); push_event("save_failed\t" + m); };
    if (v.empty() || end - start < TPS / 2) return fail("Nothing recorded yet", "Nothing has been recorded yet. Try again in a second.");
    std::wstring wd = wide(dir); SHCreateDirectoryExW(0, wd.c_str(), 0);
    size_t need = 0; for (auto &p : v) need += p.d->size(); for (auto &p : a) need += p.d->size();
    ULARGE_INTEGER fr; if (GetDiskFreeSpaceExW(wd.c_str(), &fr, 0, 0) && free_bytes(cfg_copy(), fr.QuadPart) < need + (32u << 20)) return fail("Storage full", "There is not enough free space on the clip drive. Free some space or choose another folder in Storage.");
    SYSTEMTIME st; GetLocalTime(&st);
    std::string base = clean_name(j.game.empty() ? src : j.game) + fmt("_%04d-%02d-%02d_%02d-%02d-%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::wstring fin; for (int k = 1;; k++) { fin = wd + L"\\" + wide(base + (k > 1 ? fmt(" (%d)", k) : "") + ".mp4"); if (GetFileAttributesW(fin.c_str()) == INVALID_FILE_ATTRIBUTES) break; }
    std::wstring tmp = fin + L".bloodclip.part"; FILE *f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return fail("Folder unavailable", "BloodClip cannot write to the clip folder. Check that the drive is connected or choose another folder in Storage.");
    setvbuf(f, 0, _IOFBF, 1 << 20);
    bool ok = mux_mp4(f, d, v, a, start, end, err); if (fclose(f)) ok = false;
    if (ok && !MoveFileExW(tmp.c_str(), fin.c_str(), MOVEFILE_WRITE_THROUGH)) { ok = false; err = "Could not finalize the clip file."; }
    if (!ok) { DWORD le = GetLastError(); DeleteFileW(tmp.c_str()); return le == ERROR_DISK_FULL ? fail("Storage full", "The drive filled up while the clip was being written.") : fail("Could not write the file", err); }
    G.save_ms = (int)((now100() - t0) / 10000);
    std::string p = utf8(fin); double len = (double)(end - start) / TPS;
    logf("saved %s (%.2fs, %d ms)", p.c_str(), len, (int)G.save_ms);
    int s = std::max(1, (int)(len + 0.5)); std::string dur = s < 60 ? fmt("%ds", s) : s % 60 ? fmt("%dm %ds", s / 60, s % 60) : fmt("%dm", s / 60);
    toast("saved", cfg_copy().i("ovl_dur", 1) ? "Clip saved \xC2\xB7 " + dur : "Clip saved"); play_sound("saved");
    push_event("saved\t" + p + "\t" + dur); lib_scan();
}
void save_thread() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    // Leftovers from a crash: only files carrying our own temp suffix.
    WIN32_FIND_DATAW fd; std::wstring d = wide(cfg_copy().s("dir"));
    if (!d.empty()) { HANDLE h = FindFirstFileW((d + L"\\*.bloodclip.part").c_str(), &fd); if (h != INVALID_HANDLE_VALUE) { do DeleteFileW((d + L"\\" + fd.cFileName).c_str()); while (FindNextFileW(h, &fd)); FindClose(h); } }
    for (;;) {
        Job j; { std::unique_lock<std::mutex> l(jm); jc.wait_for(l, std::chrono::milliseconds(200), [] { return !jobs.empty() || G.quit; }); if (jobs.empty()) { if (G.quit) return; continue; } j = jobs[0]; jobs.erase(jobs.begin()); }
        run(j); G.saving--;
    }
}
