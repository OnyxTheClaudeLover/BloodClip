// What the user sees and hears after an event: the click-through overlay and the short sounds.
// The overlay never takes focus: it is a layered, transparent, no-activate tool window on its own thread.
#include "core.h"
#include <algorithm>
#include <cmath>
#include <dwmapi.h>
#include <objidl.h>
#include <shellapi.h>
#include <shellscalingapi.h>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
extern HINSTANCE g_inst;

// ---------------------------------------------------------------- overlay
struct Note { std::string kind, text; int64_t at; };
static std::mutex nmu; static std::deque<Note> notes; static HANDLE wake; static HWND ow;

void toast(const char *kind, const std::string &text) {
    if (!cfg_copy().i("notify", 1) && strcmp(kind, "test")) return;
    std::lock_guard<std::mutex> l(nmu);
    if (notes.size() >= 4) notes.pop_front();
    notes.push_back({kind, text, now100()}); if (wake) SetEvent(wake);
}

static BOOL CALLBACK find_dev(HMONITOR m, HDC, LPRECT, LPARAM l) { auto &x = *(std::pair<std::string, HMONITOR> *)l; MONITORINFOEXW i; i.cbSize = sizeof i; GetMonitorInfoW(m, (MONITORINFO *)&i); if (utf8(i.szDevice) == x.first) x.second = m; return TRUE; }
static HMONITOR overlay_monitor(const Config &c) {
    std::string d = c.s("ovl_display", "capture");
    if (d.compare(0, 8, "monitor:") == 0) { std::pair<std::string, HMONITOR> x{d.substr(8), nullptr}; EnumDisplayMonitors(0, 0, find_dev, (LPARAM)&x); if (x.second) return x.second; }
    if (d == "capture") { HMONITOR m = G.cap_mon; MONITORINFO i; i.cbSize = sizeof i; if (m && GetMonitorInfoW(m, &i)) return m; }
    return MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

struct Card { HDC dc = 0; HBITMAP bm = 0; HGDIOBJ old = 0; int w = 0, h = 0, pad = 0; float s = 1; POINT at{0, 0};
    void drop() { if (dc) { SelectObject(dc, old); DeleteObject(bm); DeleteDC(dc); dc = 0; } } ~Card() { drop(); } };
static void round_rect(Gdiplus::GraphicsPath &p, float x, float y, float w, float h, float r) { p.AddArc(x, y, r * 2, r * 2, 180, 90); p.AddArc(x + w - r * 2, y, r * 2, r * 2, 270, 90); p.AddArc(x + w - r * 2, y + h - r * 2, r * 2, r * 2, 0, 90); p.AddArc(x, y + h - r * 2, r * 2, r * 2, 90, 90); p.CloseFigure(); }

// Draws the card once; animation only changes its position and alpha.
static void render(Card &k, const Note &n, const Config &c) {
    using namespace Gdiplus; k.drop();
    HMONITOR mon = overlay_monitor(c); UINT dx = 96, dy; GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy);
    float size = c.i("ovl_size", 100) / 100.f, s = k.s = dx / 96.f * size; const float H = 50, R = 14, PAD = 14;
    FontFamily var(L"Segoe UI Variable Text Semibold"), semi(L"Segoe UI Semibold"), plain(L"Segoe UI"); const FontFamily *ff = var.IsAvailable() ? &var : semi.IsAvailable() ? &semi : &plain;
    Font f(ff, 14, FontStyleRegular, UnitPixel); std::wstring t = wide(n.text); StringFormat sf(StringFormat::GenericTypographic()); sf.SetFormatFlags(StringFormatFlagsNoWrap); sf.SetTrimming(StringTrimmingEllipsisCharacter); sf.SetLineAlignment(StringAlignmentCenter);
    RectF box; { Bitmap m(1, 1, PixelFormat32bppPARGB); Graphics g(&m); g.SetTextRenderingHint(TextRenderingHintAntiAlias); g.MeasureString(t.c_str(), -1, &f, PointF(0, 0), &sf, &box); }
    float W = std::min(380.f, std::max(200.f, std::ceil(16 + 20 + 10 + box.Width + 20)));
    k.pad = (int)(PAD * s); k.w = (int)std::ceil((W + PAD * 2) * s); k.h = (int)std::ceil((H + PAD * 2) * s);
    HDC sd = GetDC(0); k.dc = CreateCompatibleDC(sd); ReleaseDC(0, sd); BITMAPINFO bi{}; bi.bmiHeader = {sizeof(BITMAPINFOHEADER), k.w, -k.h, 1, 32, BI_RGB}; void *bits; k.bm = CreateDIBSection(k.dc, &bi, 0, &bits, 0, 0); k.old = SelectObject(k.dc, k.bm);
    Bitmap b(k.w, k.h, k.w * 4, PixelFormat32bppPARGB, (BYTE *)bits); Graphics g(&b); g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetTextRenderingHint(TextRenderingHintAntiAlias); g.ScaleTransform(s, s); g.TranslateTransform(PAD, PAD);
    for (int i = 5; i > 0; i--) { GraphicsPath p; float e = i * 1.8f; round_rect(p, -e, -e + 3, W + e * 2, H + e * 2, R + e); SolidBrush sh(Color(9, 0, 0, 0)); g.FillPath(&sh, &p); }
    bool hc = G.sys_hc; GraphicsPath p; round_rect(p, 0.5f, 0.5f, W - 1, H - 1, R); g.SetCompositingMode(CompositingModeSourceCopy);
    SolidBrush bg(Color(hc ? 255 : (BYTE)(255 * std::max(40, std::min(100, c.i("ovl_opacity", 94))) / 100), 11, 12, 14)); g.FillPath(&bg, &p); g.SetCompositingMode(CompositingModeSourceOver);
    Pen bd(hc ? Color(255, 255, 255, 255) : Color(44, 255, 255, 255), 1); g.DrawPath(&bd, &p);
    // Shape carries the meaning as well as colour: tick, exclamation triangle, or bar.
    bool good = n.kind == "saved" || n.kind == "test", bad = n.kind == "error" || n.kind == "warn"; Color ink = good ? Color(255, 72, 199, 142) : n.kind == "error" ? Color(255, 255, 101, 119) : bad ? Color(255, 233, 185, 73) : Color(255, 165, 167, 176);
    Pen pn(ink, 2.2f); pn.SetStartCap(LineCapRound); pn.SetEndCap(LineCapRound); pn.SetLineJoin(LineJoinRound); float cy = H / 2;
    if (good) { PointF q[3] = {{18, cy + 0.5f}, {23.5f, cy + 6}, {34, cy - 6}}; g.DrawLines(&pn, q, 3); }
    else if (bad) { PointF q[3] = {{26, cy - 8}, {35, cy + 7.5f}, {17, cy + 7.5f}}; g.DrawPolygon(&pn, q, 3); g.DrawLine(&pn, 26.f, cy - 1.5f, 26.f, cy + 1.5f); g.DrawLine(&pn, 26.f, cy + 4.6f, 26.f, cy + 4.7f); }
    else g.DrawLine(&pn, 19.f, cy, 33.f, cy);
    SolidBrush w(Color(255, 244, 244, 245)); g.DrawString(t.c_str(), -1, &f, RectF(46, 0, W - 46 - 14, H - 1), &sf, &w);
    MONITORINFO mi; mi.cbSize = sizeof mi; GetMonitorInfoW(mon, &mi); int margin = (int)(22 * dx / 96.f);
    k.at = {mi.rcWork.right - margin - (k.w - k.pad), mi.rcWork.top + margin - k.pad};
}
static void place(Card &k, double a, double slide) {
    POINT o{0, 0}, at{k.at.x + (LONG)std::lround(slide * k.s), k.at.y}; SIZE sz{k.w, k.h}; BLENDFUNCTION bf{AC_SRC_OVER, 0, (BYTE)std::lround(std::max(0.0, std::min(1.0, a)) * 255), AC_SRC_ALPHA};
    UpdateLayeredWindow(ow, 0, &at, &sz, k.dc, &o, 0, &bf, ULW_ALPHA);
}
static LRESULT CALLBACK oproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT; if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, m, w, l);
}
static bool exclusive_fullscreen() { QUERY_USER_NOTIFICATION_STATE s; return SUCCEEDED(SHQueryUserNotificationState(&s)) && s == QUNS_RUNNING_D3D_FULL_SCREEN; }

void overlay_thread() {
    CoInitializeEx(0, COINIT_APARTMENTTHREADED); SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ULONG_PTR gp; Gdiplus::GdiplusStartupInput gi; Gdiplus::GdiplusStartup(&gp, &gi, 0); wake = CreateEventW(0, FALSE, FALSE, 0);
    WNDCLASSW t{}; t.lpfnWndProc = oproc; t.hInstance = g_inst; t.lpszClassName = L"BloodClipOverlay"; RegisterClassW(&t);
    ow = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"BloodClipOverlay", L"", WS_POPUP, 0, 0, 1, 1, 0, 0, g_inst, 0);
    G.ovl_excluded = SetWindowDisplayAffinity(ow, 0x11 /*WDA_EXCLUDEFROMCAPTURE, Windows 10 2004*/) != 0;
    enum { IDLE, IN_, HOLD, OUT_ } st = IDLE; Card k; Note cur; int count = 0; int64_t t0 = 0, out_at = 0;
    while (!G.quit) {
        int64_t n = now100(); bool next = false; Config c = cfg_copy(); bool still = !c.i("ovl_anim", 1) || c.i("reduced_motion") || G.sys_calm; Note nn;
        { std::lock_guard<std::mutex> l(nmu);
          if (!notes.empty()) { bool merge = st != IDLE && st != OUT_ && cur.kind == "saved" && notes[0].kind == "saved";
            // Another save folds into the visible card; anything else waits until this one has been readable.
            if (st == IDLE || merge || (st == HOLD && n - t0 > TPS * 9 / 10)) { nn = notes[0]; notes.pop_front(); next = true; if (merge) { count++; size_t dot = nn.text.find(" \xC2\xB7 "); nn.text = fmt("%d clips saved", count) + (dot == std::string::npos ? "" : nn.text.substr(dot)); } else count = 1; } } }
        if (next) {
            bool visible = st != IDLE; cur = nn; int hold = std::max(1, c.i("ovl_ms", 2500));
            if (exclusive_fullscreen()) { logf("overlay skipped: exclusive full screen, sound only"); continue; }
            render(k, cur, c); t0 = now100(); out_at = t0 + (int64_t)hold * 10000; if (visible || still) { place(k, 1, 0); st = HOLD; } else { place(k, 0, 16); st = IN_; }
            SetWindowPos(ow, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | (visible ? 0 : SWP_SHOWWINDOW));
            G.ovl_ms = (int)((now100() - cur.at) / 10000); logf("overlay \"%s\" after %d ms", cur.text.c_str(), (int)G.ovl_ms); continue;
        }
        MSG m; while (PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        DWORD wait = 500;
        if (st == IN_) { double x = (double)(n - t0) / (TPS / 5); if (x >= 1) { place(k, 1, 0); st = HOLD; } else { double e = 1 - std::pow(1 - x, 3); place(k, e, 16 * (1 - e)); } wait = 0; }
        else if (st == HOLD) { if (n >= out_at) { st = OUT_; t0 = n; wait = 0; } else wait = (DWORD)std::min<int64_t>((out_at - n) / 10000 + 1, 100); }
        else if (st == OUT_) { double x = still ? 1 : (double)(n - t0) / (TPS * 16 / 100); if (x >= 1) { ShowWindow(ow, SW_HIDE); k.drop(); st = IDLE; } else { place(k, 1 - x * x, 0); } wait = 0; }
        if (wait) MsgWaitForMultipleObjects(1, &wake, FALSE, wait, QS_ALLINPUT); else if (st != IDLE && FAILED(DwmFlush())) Sleep(8); // paced by the compositor's refresh rate
    }
    k.drop(); DestroyWindow(ow); Gdiplus::GdiplusShutdown(gp); CoUninitialize();
}

// ---------------------------------------------------------------- sounds
static const char *EV[] = {"saved", "failed", "started", "paused", "mic"};
struct Sound { std::string path; int vol = -1; std::vector<uint8_t> wav; };
static std::mutex smu; static Sound bank[5]; static std::vector<uint8_t> playing;

static std::vector<int16_t> decode(const std::string &path) { // any format Media Foundation reads, first 3 seconds
    std::vector<int16_t> o; Com<IMFSourceReader> r; if (FAILED(MFCreateSourceReaderFromURL(wide(path).c_str(), 0, r.put()))) return o;
    r->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE); r->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE); Com<IMFMediaType> t; MFCreateMediaType(t.put()); t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); t->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16); t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2); t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000); t->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4); t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 192000);
    if (FAILED(r->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, t))) return o;
    while (o.size() < 48000 * 2 * 3) { DWORD f = 0; Com<IMFSample> s; if (FAILED(r->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, 0, &f, 0, s.put())) || (f & MF_SOURCE_READERF_ENDOFSTREAM)) break; if (!s) continue; Com<IMFMediaBuffer> b; BYTE *p; DWORD n; if (FAILED(s->ConvertToContiguousBuffer(b.put())) || FAILED(b->Lock(&p, 0, &n))) break; o.insert(o.end(), (int16_t *)p, (int16_t *)p + n / 2); b->Unlock(); }
    if (o.size() > 48000 * 2 * 3) o.resize(48000 * 2 * 3); return o;
}
// The bundled sounds are 48 kHz 16-bit mono; reading them needs no codec.
static std::vector<int16_t> bundled(const std::string &path) {
    std::vector<int16_t> o; FILE *f = _wfopen(wide(path).c_str(), L"rb"); if (!f) return o; std::vector<uint8_t> b(400000); b.resize(fread(b.data(), 1, b.size(), f)); fclose(f);
    if (b.size() < 46 || memcmp(&b[0], "RIFF", 4) || memcmp(&b[36], "data", 4)) return o; for (size_t i = 44; i + 1 < b.size(); i += 2) { int16_t v; memcpy(&v, &b[i], 2); o.push_back(v); o.push_back(v); } return o;
}
static bool load(int i, const Config &c) {
    int vol = std::max(0, std::min(100, c.i("snd_vol", 40))); std::string p = c.s(fmt("snd_file_%s", EV[i]).c_str());
    bool own = !p.empty(); if (!own) { wchar_t b[MAX_PATH]; GetModuleFileNameW(0, b, MAX_PATH); std::wstring w = b; p = utf8(w.substr(0, w.find_last_of(L'\\'))) + "\\assets\\sounds\\" + EV[i] + ".wav"; }
    Sound &s = bank[i]; if (s.path == p && s.vol == vol) return !s.wav.empty(); s.path = p; s.vol = vol; s.wav.clear();
    CoInitializeEx(0, COINIT_MULTITHREADED); MFStartup(MF_VERSION, MFSTARTUP_LITE); auto pcm = own ? decode(p) : bundled(p); MFShutdown();
    if (pcm.empty()) { logf("sound %s could not be read", p.c_str()); return false; }
    double g = vol / 100.0; g *= g; // perceived loudness is closer to the square
    uint32_t n = (uint32_t)pcm.size() * 2; s.wav.resize(44 + n); auto u = [&](int at, uint32_t v) { memcpy(&s.wav[at], &v, 4); };
    memcpy(&s.wav[0], "RIFF", 4); u(4, 36 + n); memcpy(&s.wav[8], "WAVEfmt ", 8); u(16, 16); u(20, 1 | 2 << 16); u(24, 48000); u(28, 192000); u(32, 4 | 16 << 16); memcpy(&s.wav[36], "data", 4); u(40, n);
    for (size_t k = 0; k < pcm.size(); k++) { int16_t v = (int16_t)std::lround(pcm[k] * g); memcpy(&s.wav[44 + k * 2], &v, 2); }
    return true;
}
bool sound_readable(const std::string &path) { CoInitializeEx(0, COINIT_MULTITHREADED); MFStartup(MF_VERSION, MFSTARTUP_LITE); bool ok = !decode(path).empty(); MFShutdown(); return ok; }
void preload_sounds() { std::thread([] { Config c = cfg_copy(); std::lock_guard<std::mutex> l(smu); for (int i = 0; i < 5; i++) load(i, c); }).detach(); }
// Plays from memory. Repeats of the same event inside 250 ms are dropped.
bool play_sound(const char *ev, bool preview) {
    Config c = cfg_copy(); int i = 0; while (i < 5 && strcmp(EV[i], ev)) i++; if (i == 5) return false;
    if (!preview && (!c.i("notify_sound", 1) || !c.i(fmt("snd_%s", ev).c_str(), 1))) return false;
    std::lock_guard<std::mutex> l(smu); static int64_t last[5]; int64_t n = now100(); if (!preview && last[i] && n - last[i] < TPS / 4) return false; last[i] = n;
    if (!load(i, c)) return false; PlaySoundW(0, 0, 0); playing = bank[i].wav; G.sounds_played++;
    return PlaySoundW((LPCWSTR)playing.data(), 0, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}
