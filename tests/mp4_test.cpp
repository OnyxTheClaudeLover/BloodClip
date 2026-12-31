// Host-side check of the ring + muxer. usage: mp4_test video.{h264,hevc,obu} codec w h fps audio.adts out.mp4 seconds
#include "../engine/mp4.h"
#include <cassert>
// Keeps sealed runs outside the ring, reusing freed ranges, and poisons them so a wrong read cannot go unnoticed.
struct Mem : Store {
    Bytes disk; std::vector<std::pair<uint64_t, size_t>> freed; size_t live = 0, most = 0;
    void seal(std::shared_ptr<Blob> b) override { uint64_t at = disk.size(); for (auto i = freed.begin(); i != freed.end(); ++i) if (i->second >= b->n) { at = i->first; freed.erase(i); break; } if (at == disk.size()) disk.resize(at + b->n); memcpy(&disk[at], b->mem.data(), b->n); b->at = at; b->stored = true; Bytes().swap(b->mem); most = std::max(most, live += b->n); }
    bool read(uint64_t at, uint8_t *p, size_t n) override { memcpy(p, &disk[at], n); return true; }
    void drop(uint64_t at, size_t n) override { memset(&disk[at], 0xEE, n); freed.push_back({at, n}); live -= n; }
};
static Bytes rd(const char *p) { FILE *f = fopen(p, "rb"); assert(f); Bytes b; int c; while ((c = fgetc(f)) != EOF) b.push_back(c); fclose(f); return b; }
int main(int n, char **v) {
    assert(n == 9);
    VideoDesc d; d.codec = atoi(v[2]); d.w = atoi(v[3]); d.h = atoi(v[4]); d.fps = atoi(v[5]);
    double secs = atof(v[8]);
    Bytes s = rd(v[1]); std::vector<Packet> pk;
    auto add = [&](const uint8_t *b, const uint8_t *e, bool key) { pk.push_back(make_packet(b, e - b, (int64_t)pk.size() * TPS / d.fps, key)); };
    if (d.codec == C_AV1) {
        const uint8_t *st = nullptr; bool key = false;
        for (auto &o : split_obus(s.data(), s.size())) { if (o.type == 2) { if (st) add(st, o.p, key); st = o.p; key = false; } if (o.type == 1) key = true; }
        add(st, s.data() + s.size(), key);
    } else {
        const uint8_t *st = s.data(); // access units start at the AUD
        for (auto &x : split_annexb(s.data(), s.size())) {
            int t = nal_type(d.codec, x);
            if (t == (d.codec == C_H264 ? 9 : 35) && x.p - 4 > st) { add(st, x.p - 4, annexb_key(d.codec, st, x.p - 4 - st)); st = x.p - 4; }
        }
        add(st, s.data() + s.size(), annexb_key(d.codec, st, s.data() + s.size() - st));
    }
    static Mem mem; Ring r; r.st = getenv("SPOOL") ? &mem : nullptr; r.keep = (int64_t)(secs * TPS);
    Bytes a = rd(v[6]); size_t i = 0, ai = 0; std::vector<Packet> ap;
    while (i + 7 < a.size()) { size_t l = (a[i + 3] & 3) << 11 | a[i + 4] << 3 | a[i + 5] >> 5; ap.push_back(make_packet(&a[i + 7], l - 7, (int64_t)ap.size() * 1024 * TPS / 48000, true)); i += l; }
    size_t peak = 0;
    for (auto &p : pk) { while (ai < ap.size() && ap[ai].pts <= p.pts) r.push_audio(ap[ai++]); r.push_video(p); peak = std::max(peak, r.v.size()); }
    assert(r.v.front().key); assert(r.span() >= r.keep || pk.size() < (size_t)(secs * d.fps));
    assert(peak <= (size_t)((secs + 2.1) * d.fps));                 // bounded: window + about one GOP
    int64_t end = pk.back().pts + TPS / d.fps, start = end - r.keep;
    std::vector<Packet> sv, sa; start = r.snapshot(start, end, sv, sa);
    FILE *f = fopen(v[7], "wb"); std::string err; bool ok = mux_mp4(f, d, sv, sa, start, end, err); fclose(f);
    if (!ok) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    Probe q; f = fopen(v[7], "rb"); assert(probe_mp4(f, q)); fclose(f);
    printf("probe %.3fs %dx%d %.2ffps %s ring=%zu pkts\n", q.dur, q.w, q.h, q.fps, q.codec.c_str(), r.v.size());
    assert(q.w == d.w && q.h == d.h);
    r.max_bytes = 1; r.trim(); size_t keys = 0; for (auto &p : r.v) keys += p.key; assert(keys == 1); // byte cap keeps one GOP
    if (r.st) { sv.clear(); sa.clear(); size_t kept = 0; for (auto &p : r.v) kept += p.n; assert(mem.most > 0); r.clear(); assert(mem.live == 0); printf("spooled, most %zu bytes\n", mem.most); }
}
