// Portable MP4 muxer + prober and the compressed packet ring. No Windows dependencies, so
// tests/mp4_test.cpp can exercise it on any host.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

typedef std::vector<uint8_t> Bytes;
enum Codec { C_H264 = 0, C_HEVC = 1, C_AV1 = 2 };
static const int64_t TPS = 10000000; // 100 ns ticks per second

// Where the replay's bytes live once they leave the process. Implemented by engine/spool.cpp on Windows.
struct Store {
    std::mutex mu; // guards every Blob's `mem` and `at`
    virtual ~Store() {}
    virtual void seal(std::shared_ptr<struct Blob> b) = 0;              // `b` is full: write it out when convenient
    virtual bool read(uint64_t at, uint8_t *p, size_t n) = 0;
    virtual void drop(uint64_t at, size_t n) = 0;                      // nothing refers to this range any more
};
// A run of packet payloads: in memory while it fills and until the store has taken it.
struct Blob {
    Store *st = nullptr; Bytes mem; uint64_t at = 0; size_t n = 0; bool stored = false;
    ~Blob() { if (stored) st->drop(at, n); }
};
struct Packet {
    std::shared_ptr<Blob> b; uint32_t off = 0, n = 0;
    int64_t pts = 0;
    bool key = false;
    size_t size() const { return n; }
};
static inline Packet make_packet(const uint8_t *p, size_t n, int64_t pts, bool key) {
    Packet k; k.b = std::make_shared<Blob>(); k.b->mem.assign(p, p + n); k.b->n = n; k.n = (uint32_t)n; k.pts = pts; k.key = key; return k;
}
// Reads payloads back, keeping the last blob: packets are read in order, so each blob is fetched about once.
struct Reader {
    std::shared_ptr<Blob> have; Bytes buf;
    bool get(const Packet &k, Bytes &out) {
        if (have != k.b) {
            std::unique_lock<std::mutex> l; if (k.b->st) l = std::unique_lock<std::mutex>(k.b->st->mu);
            if (k.b->stored) {
                if (l) l.unlock(); // our reference keeps the range from being reused
                have.reset(); buf.resize(k.b->n); if (!k.b->st->read(k.b->at, buf.data(), buf.size())) return false;
                have = k.b;
            } else { out.assign(k.b->mem.begin() + k.off, k.b->mem.begin() + k.off + k.n); return true; }
        }
        out.assign(buf.begin() + k.off, buf.begin() + k.off + k.n); return true;
    }
};

struct VideoDesc {
    int codec = C_H264, w = 0, h = 0, fps = 60;
    Bytes seq; // parameter sets as reported by the encoder (Annex B or OBU), optional
};

// ---------------------------------------------------------------- ring
// Keeps `keep` ticks of packets, always starting on a keyframe, bounded by `max_bytes`.
struct Ring {
    std::deque<Packet> v, a;
    size_t bytes = 0;
    int64_t keep = 60 * TPS;
    size_t max_bytes = (size_t)1 << 31;
    Store *st = nullptr;           // null: payloads stay in memory
    std::shared_ptr<Blob> open[2]; // runs being filled: video, audio
    static const size_t RUN = 256 << 10;

    // Moves a payload into the shared run, so thousands of packets do not each own an allocation.
    void pack(Packet &p, std::shared_ptr<Blob> &open) {
        if (!st) return;
        if (!open) { open = std::make_shared<Blob>(); open->st = st; }
        Bytes d; d.swap(p.b->mem);
        { std::lock_guard<std::mutex> l(st->mu); if (open->mem.capacity() < RUN) open->mem.reserve(RUN + RUN / 4); p.off = (uint32_t)open->mem.size(); open->mem.insert(open->mem.end(), d.begin(), d.end()); open->n = open->mem.size(); }
        p.b = open;
        if (open->n >= RUN) { st->seal(open); open.reset(); }
    }
    void clear() { v.clear(); a.clear(); v.shrink_to_fit(); a.shrink_to_fit(); open[0].reset(); open[1].reset(); bytes = 0; }
    void push_video(Packet p) {
        if (v.empty() && !p.key) return;
        bytes += p.n; pack(p, open[0]);
        v.push_back(std::move(p));
        trim();
    }
    void push_audio(Packet p) { bytes += p.n; pack(p, open[1]); a.push_back(std::move(p)); }
    int64_t span() const { return v.size() < 2 ? 0 : v.back().pts - v.front().pts; }

    void trim() {
        for (;;) {
            size_t next = 1;
            while (next < v.size() && !v[next].key) next++;
            if (next >= v.size()) break;
            // Drop the oldest GOP only when the next one still covers the window.
            bool covered = v.back().pts - v[next].pts >= keep;
            if (!covered && bytes <= max_bytes) break;
            for (size_t i = 0; i < next; i++) { bytes -= v.front().n; v.pop_front(); }
        }
        while (!a.empty() && !v.empty() && a.front().pts + TPS / 5 < v.front().pts) {
            bytes -= a.front().n;
            a.pop_front();
        }
    }

    // Copies packet references (not payloads) covering [start, end]; video begins on the keyframe
    // at or before `start`. Returns the start that could actually be honoured.
    int64_t snapshot(int64_t start, int64_t end, std::vector<Packet> &ov, std::vector<Packet> &oa) const {
        if (v.empty()) return end;
        size_t k = 0;
        for (size_t i = 0; i < v.size() && v[i].pts <= start; i++) if (v[i].key) k = i;
        start = std::max(start, v[k].pts);
        for (size_t i = k; i < v.size() && v[i].pts < end; i++) ov.push_back(v[i]);
        const int64_t adur = 1024 * TPS / 48000;
        for (auto &p : a) if (p.pts + adur > start && p.pts < end) oa.push_back(p);
        return start;
    }
};

// ---------------------------------------------------------------- bitstream helpers
struct Nal { const uint8_t *p; size_t n; };
static inline std::vector<Nal> split_annexb(const uint8_t *d, size_t n) {
    std::vector<Nal> out;
    size_t i = 0, start = SIZE_MAX;
    while (i + 3 <= n) {
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) {
            if (start != SIZE_MAX) {
                size_t e = i;
                while (e > start && d[e - 1] == 0) e--;
                if (e > start) out.push_back({d + start, e - start});
            }
            start = i + 3;
            i += 3;
        } else i++;
    }
    if (start != SIZE_MAX && n > start) out.push_back({d + start, n - start});
    return out;
}
static inline int nal_type(int codec, const Nal &n) { return codec == C_H264 ? n.p[0] & 31 : (n.p[0] >> 1) & 63; }
static inline bool is_param(int codec, int t) {
    return codec == C_H264 ? (t == 7 || t == 8 || t == 9) : (t >= 32 && t <= 35);
}
static inline bool annexb_key(int codec, const uint8_t *d, size_t n) {
    for (auto &x : split_annexb(d, n)) {
        int t = nal_type(codec, x);
        if (codec == C_H264 ? t == 5 : (t >= 16 && t <= 21)) return true;
    }
    return false;
}

struct Obu { int type; const uint8_t *p; size_t n; const uint8_t *body; size_t bn; };
static inline std::vector<Obu> split_obus(const uint8_t *d, size_t n) {
    std::vector<Obu> out;
    size_t i = 0;
    while (i < n) {
        size_t s = i;
        uint8_t h = d[i++];
        if (h & 4) i++;
        size_t len = 0;
        if (h & 2) {
            for (int k = 0; k < 8 && i < n; k++) { uint8_t b = d[i++]; len |= (size_t)(b & 127) << (7 * k); if (!(b & 128)) break; }
        } else len = n > i ? n - i : 0;
        if (i > n || len > n - i) break;
        out.push_back({(h >> 3) & 15, d + s, i + len - s, d + i, len});
        i += len;
    }
    return out;
}

struct Bits {
    const uint8_t *p; size_t n, i = 0;
    uint32_t get(int c) { uint32_t v = 0; while (c--) { v = v << 1 | (i / 8 < n ? p[i / 8] >> (7 - i % 8) & 1 : 0); i++; } return v; }
};

// ---------------------------------------------------------------- boxes
struct Box {
    Bytes b;
    void u8(int v) { b.push_back((uint8_t)v); }
    void u16(int v) { u8(v >> 8); u8(v); }
    void u32(uint32_t v) { u16(v >> 16); u16(v & 65535); }
    void u64(uint64_t v) { u32((uint32_t)(v >> 32)); u32((uint32_t)v); }
    void s(const char *t) { b.insert(b.end(), t, t + strlen(t)); }
    void raw(const uint8_t *p, size_t n) { b.insert(b.end(), p, p + n); }
    void zero(int n) { b.insert(b.end(), n, 0); }
    void box(const char *t, const Box &c) { u32((uint32_t)c.b.size() + 8); s(t); raw(c.b.data(), c.b.size()); }
    void full(const char *t, uint32_t vf, const Box &c) { u32((uint32_t)c.b.size() + 12); s(t); u32(vf); raw(c.b.data(), c.b.size()); }
};

static inline Bytes codec_config(const VideoDesc &d, const Bytes &first, std::string &err) {
    Box o;
    Bytes src = d.seq;
    src.insert(src.end(), first.begin(), first.end()); // in-band sets win when present
    if (d.codec == C_AV1) {
        Bytes sh;
        for (auto &x : split_obus(src.data(), src.size())) if (x.type == 1) { sh.assign(x.p, x.p + x.n); break; }
        // The encoder header and the first frame are separate OBU streams; retry on the frame alone.
        if (sh.empty())
            for (auto &x : split_obus(first.data(), first.size())) if (x.type == 1) { sh.assign(x.p, x.p + x.n); break; }
        if (sh.empty()) { err = "AV1 sequence header missing"; return {}; }
        auto ob = split_obus(sh.data(), sh.size())[0];
        Bits b{ob.body, ob.bn};
        int prof = b.get(3); b.get(1);
        int level = 8, tier = 0;
        if (b.get(1)) level = b.get(5);
        else if (!b.get(1)) { b.get(1); b.get(5); b.get(12); level = b.get(5); if (level > 7) tier = b.get(1); }
        o.u8(0x81); o.u8(prof << 5 | level); o.u8(tier << 7 | 0x0C); o.u8(0);
        o.raw(sh.data(), sh.size());
        return o.b;
    }
    Bytes vps, sps, pps;
    for (auto &x : split_annexb(src.data(), src.size())) {
        int t = nal_type(d.codec, x);
        Bytes n(x.p, x.p + x.n);
        if (d.codec == C_H264) { if (t == 7) sps = n; if (t == 8) pps = n; }
        else { if (t == 32) vps = n; if (t == 33) sps = n; if (t == 34) pps = n; }
    }
    if (sps.size() < 4 || pps.empty()) { err = "video parameter sets missing"; return {}; }
    if (d.codec == C_H264) {
        o.u8(1); o.u8(sps[1]); o.u8(sps[2]); o.u8(sps[3]); o.u8(0xFF); o.u8(0xE1);
        o.u16((int)sps.size()); o.raw(sps.data(), sps.size());
        o.u8(1); o.u16((int)pps.size()); o.raw(pps.data(), pps.size());
        if (sps[1] == 100) { o.u8(0xFD); o.u8(0xF8); o.u8(0xF8); o.u8(0); }
        return o.b;
    }
    Bytes r; // SPS without emulation prevention, enough for profile_tier_level
    for (size_t i = 0; i < sps.size() && r.size() < 16; i++) {
        if (i > 2 && sps[i] == 3 && sps[i - 1] == 0 && sps[i - 2] == 0) continue;
        r.push_back(sps[i]);
    }
    r.resize(16);
    o.u8(1); o.raw(&r[3], 12);
    o.u16(0xF000); o.u8(0xFC); o.u8(0xFD); o.u8(0xF8); o.u8(0xF8); o.u16(0);
    o.u8(((r[2] >> 1 & 7) + 1) << 3 | (r[2] & 1) << 2 | 3);
    std::vector<std::pair<int, Bytes *>> sets;
    if (!vps.empty()) sets.push_back({32, &vps});
    sets.push_back({33, &sps}); sets.push_back({34, &pps});
    o.u8((int)sets.size());
    for (auto &e : sets) { o.u8(0x80 | e.first); o.u16(1); o.u16((int)e.second->size()); o.raw(e.second->data(), e.second->size()); }
    return o.b;
}

static inline Bytes to_sample(int codec, const Bytes &d) {
    Bytes o;
    o.reserve(d.size() + 16);
    if (codec == C_AV1) {
        for (auto &x : split_obus(d.data(), d.size())) if (x.type != 2) o.insert(o.end(), x.p, x.p + x.n);
        return o;
    }
    for (auto &x : split_annexb(d.data(), d.size())) {
        if (is_param(codec, nal_type(codec, x))) continue;
        uint32_t n = (uint32_t)x.n;
        uint8_t l[4] = {(uint8_t)(n >> 24), (uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n};
        o.insert(o.end(), l, l + 4);
        o.insert(o.end(), x.p, x.p + x.n);
    }
    return o;
}

struct Track {
    bool video;
    uint32_t ts;                      // media timescale
    std::vector<uint32_t> size, delta;
    std::vector<uint64_t> chunk_off;  // relative to mdat payload
    std::vector<uint32_t> chunk_n;
    std::vector<uint32_t> keys;       // 1-based
    int64_t media_start = 0, dur_ticks = 0; // edit list: start in media units, length in 100 ns
    Bytes entry;                      // stsd child box
};

static inline Box trak_box(const Track &t, int id, int w, int h, uint64_t base, bool big) {
    const uint32_t MT = 90000;
    uint64_t md = 0;
    for (auto d : t.delta) md += d;
    uint32_t pres = (uint32_t)(t.dur_ticks * MT / TPS);
    Box tk; tk.u32(0); tk.u32(0); tk.u32(id); tk.u32(0); tk.u32(pres); tk.zero(8); tk.u16(0); tk.u16(0);
    tk.u16(t.video ? 0 : 0x100); tk.u16(0);
    const uint32_t mat[9] = {0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000};
    for (auto m : mat) tk.u32(m);
    tk.u32((uint32_t)(t.video ? w : 0) << 16); tk.u32((uint32_t)(t.video ? h : 0) << 16);
    Box el; el.u32(1); el.u32(pres); el.u32((uint32_t)t.media_start); el.u32(0x10000);
    Box elst; elst.full("elst", 0, el);
    Box mh; mh.u32(0); mh.u32(0); mh.u32(t.ts); mh.u32((uint32_t)md); mh.u16(0x55C4); mh.u16(0);
    Box hd; hd.u32(0); hd.s(t.video ? "vide" : "soun"); hd.zero(12); hd.s(t.video ? "BloodClip Video" : "BloodClip Audio"); hd.u8(0);
    Box stsd; stsd.u32(1); stsd.raw(t.entry.data(), t.entry.size());
    Box stts; std::vector<std::pair<uint32_t, uint32_t>> runs;
    for (auto d : t.delta) { if (!runs.empty() && runs.back().second == d) runs.back().first++; else runs.push_back({1, d}); }
    stts.u32((uint32_t)runs.size()); for (auto &r : runs) { stts.u32(r.first); stts.u32(r.second); }
    Box stsz; stsz.u32(0); stsz.u32((uint32_t)t.size.size()); for (auto s : t.size) stsz.u32(s);
    Box stsc; std::vector<std::pair<uint32_t, uint32_t>> cr;
    for (size_t i = 0; i < t.chunk_n.size(); i++) if (cr.empty() || cr.back().second != t.chunk_n[i]) cr.push_back({(uint32_t)i + 1, t.chunk_n[i]});
    stsc.u32((uint32_t)cr.size()); for (auto &c : cr) { stsc.u32(c.first); stsc.u32(c.second); stsc.u32(1); }
    Box co; co.u32((uint32_t)t.chunk_off.size()); for (auto o : t.chunk_off) { if (big) co.u64(base + o); else co.u32((uint32_t)(base + o)); }
    Box stbl; stbl.full("stsd", 0, stsd); stbl.full("stts", 0, stts); stbl.full("stsc", 0, stsc); stbl.full("stsz", 0, stsz);
    stbl.full(big ? "co64" : "stco", 0, co);
    if (t.video) { Box ss; ss.u32((uint32_t)t.keys.size()); for (auto k : t.keys) ss.u32(k); stbl.full("stss", 0, ss); }
    Box url; url.full("url ", 1, Box()); Box dref; dref.u32(1); dref.raw(url.b.data(), url.b.size());
    Box dinf; dinf.full("dref", 0, dref);
    Box minf; if (t.video) { Box v; v.zero(8); minf.full("vmhd", 1, v); } else { Box v; v.zero(4); minf.full("smhd", 0, v); }
    minf.box("dinf", dinf); minf.box("stbl", stbl);
    Box mdia; mdia.full("mdhd", 0, mh); mdia.full("hdlr", 0, hd); mdia.box("minf", minf);
    Box tr; tr.full("tkhd", 3, tk); tr.box("edts", elst); tr.box("mdia", mdia);
    return tr;
}

// Writes a fast-start MP4 presenting exactly [start, end). Returns false and fills `err` on failure.
static inline bool mux_mp4(FILE *f, const VideoDesc &d, const std::vector<Packet> &v, const std::vector<Packet> &a,
                           int64_t start, int64_t end, std::string &err) {
    if (v.empty() || !v[0].key) { err = "no keyframe in the replay buffer yet"; return false; }
    Reader rv, ra; Bytes raw; // one packet at a time: a ten minute clip must not be copied into memory to be saved
    auto lost = [&] { err = "the replay could not be read back"; return false; };
    if (!rv.get(v[0], raw)) return lost();
    Bytes cfg = codec_config(d, raw, err);
    if (cfg.empty()) return false;
    Track vt{}, at{};
    vt.video = true; vt.ts = d.fps * 1000; at.video = false; at.ts = 48000;
    auto vtick = [&](int64_t p) { return ((p - v[0].pts) * (int64_t)vt.ts + TPS / 2) / TPS; };
    for (size_t i = 0; i < v.size(); i++) {
        if (!rv.get(v[i], raw)) return lost();
        vt.size.push_back((uint32_t)to_sample(d.codec, raw).size());
        int64_t nx = i + 1 < v.size() ? vtick(v[i + 1].pts) : std::max(vtick(end), vtick(v[i].pts) + 1);
        vt.delta.push_back((uint32_t)std::max<int64_t>(1, nx - vtick(v[i].pts)));
        if (v[i].key) vt.keys.push_back((uint32_t)i + 1);
    }
    for (auto &p : a) { at.size.push_back(p.n); at.delta.push_back(1024); }
    vt.media_start = vtick(start); vt.dur_ticks = end - start;
    if (!a.empty()) {
        // Silence before the first audio packet is shifted onto the first sample's duration.
        int64_t lead = (a[0].pts - start) * 48000 / TPS;
        if (lead > 0) { at.media_start = 0; at.delta[0] += (uint32_t)lead; }
        else at.media_start = -lead;
        at.dur_ticks = end - start;
    }
    // Interleave half-second chunks.
    uint64_t off = 0;
    std::vector<std::pair<bool, std::pair<size_t, size_t>>> plan;
    size_t i = 0, j = 0;
    for (int64_t t = v[0].pts; i < v.size() || j < a.size(); t += TPS / 2) {
        size_t i0 = i, j0 = j; uint64_t o0 = off;
        while (i < v.size() && v[i].pts < t + TPS / 2) off += vt.size[i++];
        if (i > i0) { vt.chunk_off.push_back(o0); vt.chunk_n.push_back((uint32_t)(i - i0)); plan.push_back({true, {i0, i}}); }
        o0 = off;
        while (j < a.size() && (a[j].pts < t + TPS / 2 || i >= v.size())) off += at.size[j++];
        if (j > j0) { at.chunk_off.push_back(o0); at.chunk_n.push_back((uint32_t)(j - j0)); plan.push_back({false, {j0, j}}); }
    }
    { // sample entries
        Box e; e.zero(6); e.u16(1); e.zero(16); e.u16(d.w); e.u16(d.h); e.u32(0x480000); e.u32(0x480000); e.u32(0); e.u16(1); e.zero(32); e.u16(24); e.u16(0xFFFF);
        Box c; c.raw(cfg.data(), cfg.size());
        e.box(d.codec == C_H264 ? "avcC" : d.codec == C_HEVC ? "hvcC" : "av1C", c);
        Box colr; colr.s("nclx"); colr.u16(1); colr.u16(1); colr.u16(1); colr.u8(0); e.box("colr", colr);
        Box pasp; pasp.u32(1); pasp.u32(1); e.box("pasp", pasp);
        Box o; o.box(d.codec == C_H264 ? "avc1" : d.codec == C_HEVC ? "hvc1" : "av01", e); vt.entry = o.b;
        Box s; s.zero(6); s.u16(1); s.zero(8); s.u16(2); s.u16(16); s.u32(0); s.u32(48000u << 16);
        const uint8_t es[] = {3, 25, 0, 2, 0, 4, 17, 0x40, 0x15, 0, 0, 0, 0, 2, 0xEE, 0, 0, 2, 0xEE, 0, 5, 2, 0x11, 0x90, 6, 1, 2};
        Box x; x.raw(es, sizeof es); s.full("esds", 0, x);
        Box q; q.box("mp4a", s); at.entry = q.b;
    }
    Box ft; ft.s("isom"); ft.u32(512); ft.s("isomiso2mp41");
    Box head; head.box("ftyp", ft);
    bool big = off > 0xF0000000ull;
    auto moov = [&](uint64_t base) {
        Box m, mv; mv.u32(0); mv.u32(0); mv.u32(90000); mv.u32((uint32_t)((end - start) * 90000 / TPS)); mv.u32(0x10000); mv.u16(0x100); mv.zero(10);
        const uint32_t mat[9] = {0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000};
        for (auto q : mat) mv.u32(q);
        mv.zero(24); mv.u32(a.empty() ? 2 : 3);
        m.full("mvhd", 0, mv); m.box("trak", trak_box(vt, 1, d.w, d.h, base, big));
        if (!a.empty()) m.box("trak", trak_box(at, 2, 0, 0, base, big));
        Box o; o.box("moov", m); return o.b;
    };
    size_t ms = moov(0).size();
    Bytes mb = moov(head.b.size() + ms + 16);
    Box mh; mh.u32(1); mh.s("mdat"); mh.u64(off + 16);
    bool ok = fwrite(head.b.data(), 1, head.b.size(), f) == head.b.size() && fwrite(mb.data(), 1, mb.size(), f) == mb.size() && fwrite(mh.b.data(), 1, 16, f) == 16;
    for (auto &p : plan) for (size_t k = p.second.first; ok && k < p.second.second; k++) {
        if (!(p.first ? rv.get(v[k], raw) : ra.get(a[k], raw))) return lost();
        Bytes s = p.first ? to_sample(d.codec, raw) : raw;
        ok = fwrite(s.data(), 1, s.size(), f) == s.size();
    }
    if (ok) ok = fflush(f) == 0;
    if (!ok) err = "disk write failed (is the drive full?)";
    return ok;
}

// ---------------------------------------------------------------- prober
struct Probe { double dur = 0, fps = 0; int w = 0, h = 0; std::string codec; };
static inline bool probe_mp4(FILE *f, Probe &o) {
    auto r32 = [](const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; };
    Bytes moov;
    int64_t pos = 0;
    for (int guard = 0; guard < 64; guard++) {
        uint8_t h[16];
#ifdef _WIN32
        _fseeki64(f, pos, SEEK_SET);
#else
        fseeko(f, pos, SEEK_SET);
#endif
        if (fread(h, 1, 8, f) != 8) break;
        uint64_t n = r32(h); int hs = 8;
        if (n == 1) { if (fread(h + 8, 1, 8, f) != 8) break; n = (uint64_t)r32(h + 8) << 32 | r32(h + 12); hs = 16; }
        if (n < (uint64_t)hs) break;
        if (!memcmp(h + 4, "moov", 4)) { if (n > 64u << 20) return false; moov.resize(n - hs); if (fread(moov.data(), 1, moov.size(), f) != moov.size()) return false; break; }
        pos += (int64_t)n;
    }
    if (moov.empty()) return false;
    struct Cur { uint32_t ts = 0; uint64_t dur = 0; uint32_t samples = 0; bool video = false; int w = 0, h = 0; std::string c; } t;
    std::function<void(size_t, size_t)> walk = [&](size_t i, size_t e) {
        while (i + 8 <= e) {
            size_t n = r32(&moov[i]);
            if (n < 8 || n > e - i) return;
            std::string k((char *)&moov[i + 4], 4);
            const uint8_t *b = &moov[i] + 8; size_t bn = n - 8;
            if (k == "trak") { t = Cur(); walk(i + 8, i + n); if (t.video && t.w && !o.w) { o.w = t.w; o.h = t.h; o.codec = t.c; if (t.dur) o.fps = (double)t.samples * t.ts / t.dur; } }
            else if (k == "mdia" || k == "minf" || k == "stbl") walk(i + 8, i + n);
            else if (k == "mvhd" && bn >= 32) o.dur = b[0] ? (double)((uint64_t)r32(b + 24) << 32 | r32(b + 28)) / std::max(1u, r32(b + 20)) : (double)r32(b + 16) / std::max(1u, r32(b + 12));
            else if (k == "tkhd" && bn >= 84) { t.w = r32(b + bn - 8) >> 16; t.h = r32(b + bn - 4) >> 16; }
            else if (k == "mdhd" && bn >= (b[0] ? 32u : 20u)) { if (b[0]) { t.ts = r32(b + 20); t.dur = (uint64_t)r32(b + 24) << 32 | r32(b + 28); } else { t.ts = r32(b + 12); t.dur = r32(b + 16); } }
            else if (k == "hdlr" && bn >= 12) t.video = !memcmp(b + 8, "vide", 4);
            else if (k == "stsd" && bn >= 16) t.c.assign((char *)b + 12, 4);
            else if (k == "stsz" && bn >= 12) t.samples = r32(b + 8);
            i += n;
        }
    };
    walk(0, moov.size());
    return o.w > 0;
}
