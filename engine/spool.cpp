// Keeps the replay out of the process: full runs of packets go to a private temporary file, and memory that is no
// longer in use is handed back to Windows. The file is marked temporary, so Windows holds it in its own file cache
// and writes it to the drive only when something else needs the memory. It is deleted when its handle closes, which
// Windows also does after a crash.
#include "core.h"
#include <psapi.h>

struct Spool : Store {
    HANDLE f = INVALID_HANDLE_VALUE; uint64_t end = 0, size = 0; std::map<uint64_t, uint64_t> holes; // under hm
    std::mutex hm, qm; std::condition_variable qc; std::deque<std::shared_ptr<Blob>> q; std::thread w; bool stop = false; std::atomic<bool> bad{false};

    bool open() {
        std::wstring p = wide(G.data_dir) + L"\\replay.tmp"; DeleteFileW(p.c_str());
        f = CreateFileW(p.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED | FILE_FLAG_DELETE_ON_CLOSE, 0);
        if (f == INVALID_HANDLE_VALUE) { logf("replay file unavailable (%lu), keeping the replay in memory", GetLastError()); return false; }
        w = std::thread([this] { run(); }); return true;
    }
    void close() { { std::lock_guard<std::mutex> l(qm); stop = true; } qc.notify_one(); if (w.joinable()) w.join(); if (f != INVALID_HANDLE_VALUE) CloseHandle(f); f = INVALID_HANDLE_VALUE; }
    static OVERLAPPED at_(uint64_t at) { OVERLAPPED o{}; o.Offset = (DWORD)at; o.OffsetHigh = (DWORD)(at >> 32); return o; }
    uint64_t take(uint64_t n) {
        std::lock_guard<std::mutex> l(hm);
        for (auto i = holes.begin(); i != holes.end(); ++i) if (i->second >= n) { uint64_t at = i->first, left = i->second - n; holes.erase(i); if (left) holes[at + n] = left; return at; }
        uint64_t at = end; end += n; return at;
    }
    void drop(uint64_t at, size_t n) override {
        std::lock_guard<std::mutex> l(hm); uint64_t len = n;
        auto nx = holes.lower_bound(at); if (nx != holes.end() && at + len == nx->first) { len += nx->second; nx = holes.erase(nx); }
        if (nx != holes.begin()) { auto pv = std::prev(nx); if (pv->first + pv->second == at) { at = pv->first; len += pv->second; holes.erase(pv); } }
        if (at + len == end) end = at; else holes[at] = len;
    }
    bool read(uint64_t at, uint8_t *p, size_t n) override { DWORD d = 0; OVERLAPPED o = at_(at); return ReadFile(f, p, (DWORD)n, &d, &o) && d == n; }
    void seal(std::shared_ptr<Blob> b) override { if (bad) return; { std::lock_guard<std::mutex> l(qm); q.push_back(std::move(b)); } qc.notify_one(); }
    void run() {
        for (;;) {
            std::shared_ptr<Blob> b; { std::unique_lock<std::mutex> l(qm); qc.wait(l, [this] { return stop || !q.empty(); }); if (stop) { q.clear(); return; } b = std::move(q.front()); q.pop_front(); }
            if (b.use_count() == 1) continue; // already out of the window
            uint64_t at = take(b->n); DWORD d = 0; OVERLAPPED o = at_(at);
            if (!WriteFile(f, b->mem.data(), (DWORD)b->n, &d, &o) || d != b->n) { if (!bad.exchange(true)) logf("replay file write failed (%lu), keeping the replay in memory", GetLastError()); drop(at, b->n); continue; }
            Bytes old; { std::lock_guard<std::mutex> l(mu); b->at = at; b->stored = true; old.swap(b->mem); }
            { std::lock_guard<std::mutex> l(hm); size = std::max(size, at + b->n);
              if (size > end + (64u << 20)) { LARGE_INTEGER e; e.QuadPart = (LONGLONG)end; if (SetFilePointerEx(f, e, 0, FILE_BEGIN) && SetEndOfFile(f)) size = end; } } // the window got shorter
        }
    }
};
static Spool *sp; // lives until exit: packets hold pointers to it

Store *spool(uint64_t need) {
    static std::mutex m; std::lock_guard<std::mutex> l(m);
    ULARGE_INTEGER fr; if (!GetDiskFreeSpaceExW(wide(G.data_dir).c_str(), &fr, 0, 0) || free_bytes(cfg_copy(), fr.QuadPart) < need + (2ull << 30)) { logf("not enough free space for the replay file, keeping the replay in memory"); return nullptr; }
    if (!sp) { Spool *s = new Spool; if (!s->open()) { delete s; return nullptr; } sp = s; }
    return sp->bad ? nullptr : sp;
}
void spool_close() { if (sp) sp->close(); }
uint64_t spool_bytes() { if (!sp) return 0; std::lock_guard<std::mutex> l(sp->hm); return sp->end; }

// Drivers and codecs touch tens of megabytes while they start and little of it afterwards. Windows leaves those pages
// with the process until something else asks; returning them early costs a few soft page faults.
static size_t private_ws() {
    struct { PROCESS_MEMORY_COUNTERS_EX c; SIZE_T pws; ULONG64 shared; } m{}; m.c.cb = sizeof m;
    if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&m, sizeof m)) return m.pws;
    m.c.cb = sizeof m.c; GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&m.c, sizeof m.c); return m.c.WorkingSetSize; // before Windows 10 22H2
}
void memory_thread() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const size_t START = 14u << 20, MOST = 18u << 20, SPIKE = 24u << 20; const int64_t born = now100(); int64_t last = 0; int wait = 1;
    while (!G.quit) {
        bool young = now100() - born < 6 * TPS; Sleep(young ? 100 : 200);
        size_t p = private_ws(); G.ram10 = (int)(p * 10 >> 20); int64_t n = now100();
        if (p < START || n - last < (young || p >= SPIKE ? TPS / 5 : p >= MOST ? TPS : wait * TPS)) continue;
        // Pages that come straight back are in real use: ask less and less often, up to twice a minute.
        wait = n - last < (wait + 4) * TPS ? std::min(30, wait * 2) : 1; last = n;
        ULONG info[2] = {1, 0}; HeapSetInformation(0, (HEAP_INFORMATION_CLASS)3 /*HeapOptimizeResources*/, info, sizeof info);
        SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    }
}
