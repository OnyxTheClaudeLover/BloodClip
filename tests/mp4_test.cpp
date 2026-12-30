// Host-side check of the ring + muxer. usage: mp4_test video.{h264,hevc,obu} codec w h fps audio.adts out.mp4 seconds
#include "../engine/mp4.h"
#include <cassert>
static Bytes rd(const char *p) { FILE *f = fopen(p, "rb"); assert(f); Bytes b; int c; while ((c = fgetc(f)) != EOF) b.push_back(c); fclose(f); return b; }
int main(int n, char **v) {
    assert(n == 9);
    VideoDesc d; d.codec = atoi(v[2]); d.w = atoi(v[3]); d.h = atoi(v[4]); d.fps = atoi(v[5]);
    double secs = atof(v[8]);
    Bytes s = rd(v[1]); std::vector<Packet> pk;
    auto add = [&](const uint8_t *b, const uint8_t *e, bool key) { Packet p; p.d = std::make_shared<Bytes>(b, e); p.key = key; p.pts = (int64_t)pk.size() * TPS / d.fps; pk.push_back(p); };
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
    Ring r; r.keep = (int64_t)(secs * TPS);
    Bytes a = rd(v[6]); size_t i = 0, ai = 0; std::vector<Packet> ap;
    while (i + 7 < a.size()) { size_t l = (a[i + 3] & 3) << 11 | a[i + 4] << 3 | a[i + 5] >> 5; Packet p; p.d = std::make_shared<Bytes>(a.begin() + i + 7, a.begin() + i + l); p.pts = (int64_t)ap.size() * 1024 * TPS / 48000; ap.push_back(p); i += l; }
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
}
