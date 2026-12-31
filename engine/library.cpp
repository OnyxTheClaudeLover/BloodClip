// Clip folder scanning and thumbnails, all on one background worker.
#include "core.h"
#include <algorithm>
#include <list>
#include <objidl.h>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>

static std::mutex m; static std::condition_variable cv; static bool want_scan; static std::list<std::string> todo;
static std::string clips = "{\"rev\":0,\"clips\":[]}"; static int rev;
struct Thumb { int w = 0, h = 0; Bytes rgba; bool failed = false; };
static std::map<std::string, Thumb> cache; static std::list<std::string> lru;
static const size_t MEM_MAX = 120, DISK_MAX = 400;

void lib_scan() { { std::lock_guard<std::mutex> l(m); want_scan = true; } cv.notify_one(); }
std::string lib_json() { std::lock_guard<std::mutex> l(m); return clips; }
uint64_t lib_thumb(const std::string &p, uint8_t *out, uint64_t cap) { // w<<32|h when ready, 1 failed, 0 pending
    std::lock_guard<std::mutex> l(m); auto i = cache.find(p);
    if (i == cache.end()) { if (std::find(todo.begin(), todo.end(), p) == todo.end()) { todo.push_back(p); if (todo.size() > 60) todo.pop_front(); cv.notify_one(); } return 0; }
    if (i->second.failed) return 1;
    if (i->second.rgba.size() > cap) return 1;
    memcpy(out, i->second.rgba.data(), i->second.rgba.size()); lru.remove(p); lru.push_back(p);
    return (uint64_t)i->second.w << 32 | i->second.h;
}
static void scan() {
    std::string dir = cfg_copy().s("dir"); std::wstring wd = wide(dir); WIN32_FIND_DATAW fd;
    static std::map<std::string, std::pair<uint64_t, Probe>> known; // path -> (size ^ mtime, probe)
    struct Row { std::string path, name; uint64_t size, t; Probe p; bool ok; }; std::vector<Row> rows;
    HANDLE h = dir.empty() ? INVALID_HANDLE_VALUE : FindFirstFileW((wd + L"\\*.mp4").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) { do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        Row r; r.name = utf8(fd.cFileName); r.path = dir + "\\" + r.name; r.size = (uint64_t)fd.nFileSizeHigh << 32 | fd.nFileSizeLow;
        r.t = ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32 | fd.ftLastWriteTime.dwLowDateTime) / 10000000 - 11644473600ull;
        auto &k = known[r.path]; uint64_t sig = r.size * 31 + r.t; r.ok = true;
        if (k.first != sig) { FILE *f = _wfopen(wide(r.path).c_str(), L"rb"); Probe p; r.ok = f && probe_mp4(f, p); if (f) fclose(f); if (r.ok) k = {sig, p}; }
        r.p = k.second; rows.push_back(r);
    } while (FindNextFileW(h, &fd) && rows.size() < 5000); FindClose(h); }
    std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.t > b.t; });
    std::string s;
    for (auto &r : rows) {
        SYSTEMTIME u, lt; FILETIME ft; uint64_t x = (r.t + 11644473600ull) * 10000000; ft.dwLowDateTime = (DWORD)x; ft.dwHighDateTime = x >> 32; FileTimeToSystemTime(&ft, &u); SystemTimeToTzSpecificLocalTime(0, &u, &lt);
        static const char *mo[] = {"", "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        s += fmt("%s{\"path\":\"%s\",\"name\":\"%s\",\"size\":%llu,\"time\":%llu,\"date\":\"%d %s %d, %02d:%02d\",\"dur_ms\":%d,\"w\":%d,\"h\":%d,\"fps\":%d,\"codec\":\"%s\",\"ok\":%s}", s.empty() ? "" : ",", jesc(r.path).c_str(), jesc(r.name.substr(0, r.name.size() - 4)).c_str(), (unsigned long long)r.size, (unsigned long long)r.t, lt.wDay, mo[lt.wMonth % 13], lt.wYear, lt.wHour, lt.wMinute, (int)(r.p.dur * 1000), r.p.w, r.p.h, (int)(r.p.fps + 0.5), r.p.codec == "avc1" ? "H.264" : r.p.codec == "hvc1" || r.p.codec == "hev1" ? "HEVC" : r.p.codec == "av01" ? "AV1" : jesc(r.p.codec).c_str(), r.ok ? "true" : "false");
    }
    std::lock_guard<std::mutex> l(m); clips = fmt("{\"rev\":%d,\"clips\":[", ++rev) + s + "]}";
}

// On the graphics card only a small, already scaled frame comes back; the processor would need every reference frame in memory.
static bool decode_thumb(const std::string &path, Thumb &t, bool card) {
    Com<IMFAttributes> at; MFCreateAttributes(at.put(), 3); Com<ID3D11Device> dev; Com<IMFDXGIDeviceManager> mgr; UINT tok;
    if (card) {
        if (FAILED(D3D11CreateDevice(0, D3D_DRIVER_TYPE_HARDWARE, 0, D3D11_CREATE_DEVICE_VIDEO_SUPPORT, 0, 0, D3D11_SDK_VERSION, dev.put(), 0, 0)) || FAILED(MFCreateDXGIDeviceManager(&tok, mgr.put())) || FAILED(mgr->ResetDevice(dev, tok))) return false;
        if (auto mt = dev.as<ID3D11Multithread>()) mt->SetMultithreadProtected(TRUE); at->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, mgr); at->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE); at->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
    } else at->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    Com<IMFSourceReader> r; if (FAILED(MFCreateSourceReaderFromURL(wide(path).c_str(), at, r.put()))) return false;
    DWORD V = MF_SOURCE_READER_FIRST_VIDEO_STREAM; r->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE); r->SetStreamSelection(V, TRUE);
    Com<IMFMediaType> mt; MFCreateMediaType(mt.put()); mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (card) { Com<IMFMediaType> nt; UINT32 nw = 0, nh = 0; if (FAILED(r->GetNativeMediaType(V, 0, nt.put()))) return false; MFGetAttributeSize(nt, MF_MT_FRAME_SIZE, &nw, &nh); if (nh > 432) MFSetAttributeSize(mt, MF_MT_FRAME_SIZE, (UINT32)((uint64_t)nw * 432 / nh) & ~1u, 432); }
    if (FAILED(r->SetCurrentMediaType(V, 0, mt))) return false;
    PROPVARIANT d; PropVariantInit(&d); LONGLONG dur = 0; if (SUCCEEDED(r->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &d))) dur = d.uhVal.QuadPart;
    PROPVARIANT p; PropVariantInit(&p); p.vt = VT_I8; p.hVal.QuadPart = dur / 2; r->SetCurrentPosition(GUID_NULL, p);
    Com<IMFSample> s; for (int i = 0; i < 90 && !s; i++) { DWORD st, fl; LONGLONG ts; if (FAILED(r->ReadSample(V, 0, &st, &fl, &ts, s.put())) || fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) break; }
    if (!s) return false;
    Com<IMFMediaType> ct; r->GetCurrentMediaType(V, ct.put()); UINT32 w = 0, h = 0; MFGetAttributeSize(ct, MF_MT_FRAME_SIZE, &w, &h); INT32 stride = (INT32)MFGetAttributeUINT32(ct, MF_MT_DEFAULT_STRIDE, w * 4); if (!w || !h) return false;
    Com<IMFMediaBuffer> b; s->ConvertToContiguousBuffer(b.put()); BYTE *px; DWORD n; if (FAILED(b->Lock(&px, 0, &n))) return false;
    bool ok = n >= w * h * 4;
    if (ok) { // centre-crop to 16:9, area average down to 384x216
        const int W = 384, H = 216; t.w = W; t.h = H; t.rgba.assign(W * H * 4, 255); double k = std::min(w / (double)W, h / (double)H), ox = (w - W * k) / 2, oy = (h - H * k) / 2;
        const BYTE *top = stride < 0 ? px + (size_t)(h - 1) * -stride : px;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            int x0 = (int)(ox + x * k), x1 = std::max(x0 + 1, (int)(ox + (x + 1) * k)), y0 = (int)(oy + y * k), y1 = std::max(y0 + 1, (int)(oy + (y + 1) * k)); unsigned c[3] = {0, 0, 0}, q = 0;
            for (int j = y0; j < y1 && j < (int)h; j++) for (int i = x0; i < x1 && i < (int)w; i++) { const BYTE *s4 = top + (ptrdiff_t)j * stride + i * 4; c[0] += s4[2]; c[1] += s4[1]; c[2] += s4[0]; q++; }
            for (int z = 0; z < 3; z++) t.rgba[(y * W + x) * 4 + z] = q ? c[z] / q : 0;
        }
    }
    b->Unlock(); return ok;
}
static CLSID jpg() { CLSID c; CLSIDFromString(L"{557CF401-1A04-11D3-9A73-0000F81EF32E}", &c); return c; }
static void swap_rb(const Bytes &a, Bytes &b) { b.resize(a.size()); for (size_t i = 0; i + 3 < a.size(); i += 4) { b[i] = a[i + 2]; b[i + 1] = a[i + 1]; b[i + 2] = a[i]; b[i + 3] = 255; } }
static void make_thumb(const std::string &path) {
    Thumb t; WIN32_FILE_ATTRIBUTE_DATA fa{}; GetFileAttributesExW(wide(path).c_str(), GetFileExInfoStandard, &fa);
    uint64_t h = 1469598103934665603ull; for (unsigned char c : path + fmt("%lu%lu", fa.nFileSizeLow, fa.ftLastWriteTime.dwLowDateTime)) { h ^= c; h *= 1099511628211ull; }
    std::wstring dir = wide(G.data_dir) + L"\\thumbs"; CreateDirectoryW(dir.c_str(), 0); std::wstring f = dir + wide(fmt("\\%016llx.jpg", (unsigned long long)h));
    if (GetFileAttributesW(f.c_str()) != INVALID_FILE_ATTRIBUTES) {
        Gdiplus::Bitmap b(f.c_str()); int w = b.GetWidth(), hh = b.GetHeight(); Gdiplus::BitmapData d; Gdiplus::Rect r(0, 0, w, hh);
        if (w > 0 && w <= 1024 && b.LockBits(&r, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &d) == Gdiplus::Ok) { Bytes x(w * hh * 4); for (int y = 0; y < hh; y++) memcpy(&x[y * w * 4], (BYTE *)d.Scan0 + y * d.Stride, w * 4); b.UnlockBits(&d); swap_rb(x, t.rgba); t.w = w; t.h = hh; }
    }
    if (!t.w) {
        if (!decode_thumb(path, t, true) && !decode_thumb(path, t, false)) { t.failed = true; logf("no thumbnail for %s", path.c_str()); }
        else {
            Bytes x; swap_rb(t.rgba, x); Gdiplus::Bitmap b(t.w, t.h, t.w * 4, PixelFormat32bppRGB, x.data()); CLSID c = jpg(); b.Save(f.c_str(), &c, 0);
            // bounded disk cache, oldest first
            std::vector<std::pair<uint64_t, std::wstring>> v; WIN32_FIND_DATAW fd; HANDLE q = FindFirstFileW((dir + L"\\*.jpg").c_str(), &fd);
            if (q != INVALID_HANDLE_VALUE) { do v.push_back({(uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32 | fd.ftLastWriteTime.dwLowDateTime, fd.cFileName}); while (FindNextFileW(q, &fd)); FindClose(q); }
            if (v.size() > DISK_MAX) { std::sort(v.begin(), v.end()); for (size_t i = 0; i < v.size() - DISK_MAX; i++) DeleteFileW((dir + L"\\" + v[i].second).c_str()); }
        }
    }
    std::lock_guard<std::mutex> l(m); cache[path] = std::move(t); lru.remove(path); lru.push_back(path);
    while (lru.size() > MEM_MAX) { cache.erase(lru.front()); lru.pop_front(); }
}
void library_thread() {
    CoInitializeEx(0, COINIT_MULTITHREADED); MFStartup(MF_VERSION, MFSTARTUP_FULL); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST); ULONG_PTR gp; Gdiplus::GdiplusStartupInput gi; Gdiplus::GdiplusStartup(&gp, &gi, 0);
    while (!G.quit) {
        std::string p; bool sc = false;
        { std::unique_lock<std::mutex> l(m); cv.wait_for(l, std::chrono::milliseconds(300), [] { return want_scan || !todo.empty() || G.quit; }); if (want_scan) { want_scan = false; sc = true; } else if (!todo.empty()) { p = todo.back(); } }
        if (sc) scan();
        else if (!p.empty()) { make_thumb(p); std::lock_guard<std::mutex> l(m); todo.remove(p); }
    }
    { std::lock_guard<std::mutex> l(m); cache.clear(); } Gdiplus::GdiplusShutdown(gp); MFShutdown(); CoUninitialize();
}
