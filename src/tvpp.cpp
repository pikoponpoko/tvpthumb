// .tvpp を読んでサムネイルの絵を作る（tvpp.h）
#include "tvpp.h"

#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace tvpp {
namespace {

const uint32_t PROJECT = 0x3384780e, SCENE = 0x338631b2, CLIP = 0x3389b846;
const uint32_t KV_PROJECT = 0x3385553a, KV_CLIP = 0x3387e34a, CLIP_DATA = 0x33871154;
const int TILE = 64;
const uint64_t MAX_META = 16u << 20;   // 設定・メモのチャンクの上限（壊れたファイルで大きく取らない）

uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
uint64_t be64(const uint8_t* p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
uint32_t tag(const char* s) { return (uint32_t)(uint8_t)s[0] << 24 | (uint32_t)(uint8_t)s[1] << 16 | (uint32_t)(uint8_t)s[2] << 8 | (uint8_t)s[3]; }

bool fail(std::string* err, const std::string& m) {
    if (err) *err = m;
    return false;
}

// 小さな読み（チャンクの頭）をまとめる窓。大きな中身はそのまま読む
class Reader {
public:
    explicit Reader(Source& s) : src_(s), size_(s.size()) {}
    uint64_t size() const { return size_; }
    bool read(uint64_t off, void* buf, size_t n) {
        if (off > size_ || n > size_ - off) return false;
        if (n > WIN / 4) return src_.read(off, buf, n);
        if (!(off >= base_ && off + n <= base_ + len_)) {
            // すぐ先なら 64 KB まとめて、大きな絵を飛び越えた先なら 4 KB だけ読む（大きな .tvpp で読みすぎない）
            bool near = len_ && off >= base_ && off < base_ + len_ + SMALL;
            size_t want = (size_t)std::min<uint64_t>(std::max(n, near ? WIN : SMALL), size_ - off);
            win_.resize(WIN);
            if (!src_.read(off, win_.data(), want)) return false;
            base_ = off;
            len_ = want;
        }
        memcpy(buf, win_.data() + (off - base_), n);
        return true;
    }
    bool bytes(uint64_t off, size_t n, std::vector<uint8_t>& out) {
        out.resize(n);
        return n == 0 || read(off, out.data(), n);
    }

private:
    static constexpr size_t WIN = 64 * 1024, SMALL = 4096;
    Source& src_;
    uint64_t size_;
    std::vector<uint8_t> win_;
    uint64_t base_ = 0;
    size_t len_ = 0;
};

struct Node {
    uint32_t kind;
    uint64_t start, size;   // 中身は start + 24 から size バイト
};

bool children(Reader& r, uint64_t start, uint64_t end, std::vector<Node>& out, std::string* err) {
    uint64_t pos = start;
    while (pos + 24 <= end) {
        uint8_t h[24];
        if (!r.read(pos, h, 24)) return fail(err, "チャンクの頭が読めない");
        Node n{be32(h), pos, be64(h + 16)};
        if (n.size > end - pos - 24) return fail(err, "チャンクの大きさが合わない");
        out.push_back(n);
        pos += 24 + n.size;
    }
    if (pos != end) return fail(err, "チャンクの木の終わりが合わない");
    return true;
}

typedef std::vector<std::pair<std::u16string, std::u16string>> KV;

bool kv_decode(const std::vector<uint8_t>& b, KV& out) {
    if (b.size() < 4) return false;
    uint32_t n = be32(b.data());
    size_t i = 4;
    for (uint32_t k = 0; k < n; k++) {
        std::u16string pair[2];
        for (int j = 0; j < 2; j++) {
            if (i + 2 > b.size()) return false;
            size_t m = (size_t)b[i] << 8 | b[i + 1];
            i += 2;
            if (i + 2 * m > b.size()) return false;
            pair[j].resize(m);
            for (size_t q = 0; q < m; q++) pair[j][q] = (char16_t)((b[i + 2 * q] << 8) | b[i + 2 * q + 1]);
            i += 2 * m;
        }
        out.push_back(std::make_pair(pair[0], pair[1]));
    }
    return true;
}

std::u16string u16(const char* s) {
    std::u16string o;
    while (*s) o.push_back((char16_t)(uint8_t)*s++);
    return o;
}

const std::u16string* kv_get(const KV& kv, const char* key) {
    std::u16string k = u16(key);
    for (auto& p : kv)
        if (p.first == k) return &p.second;
    return nullptr;
}

int kv_int(const KV& kv, const char* key, int dflt) {
    const std::u16string* v = kv_get(kv, key);
    if (!v || v->empty()) return dflt;
    return atoi(utf8(*v).c_str());
}

// FCFG（UTF-8 の ini）の [cameradata] の mpoints から、いちばん早いキーのカメラ
Camera camera_from_ini(const std::string& t) {
    Camera cam;
    std::map<int, std::map<std::string, double>> pts;
    bool in = false;
    size_t i = 0;
    while (i < t.size()) {
        size_t e = t.find('\n', i);
        if (e == std::string::npos) e = t.size();
        std::string line = t.substr(i, e - i);
        i = e + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.size() >= 2 && line[0] == '[' && line.back() == ']') {
            in = line == "[cameradata]";
            continue;
        }
        if (!in || line.compare(0, 8, "mpoints-") != 0) continue;
        size_t d1 = line.find('-', 8);
        size_t eq = line.find('=');
        if (d1 == std::string::npos || eq == std::string::npos || eq < d1) continue;
        int idx = atoi(line.substr(8, d1 - 8).c_str());
        pts[idx][line.substr(d1 + 1, eq - d1 - 1)] = atof(line.c_str() + eq + 1);
    }
    double best = 1e300;
    for (auto& kv : pts) {
        auto& m = kv.second;
        if (!m.count("x") || !m.count("y")) continue;
        double inst = m.count("instant") ? m["instant"] : 0;
        if (inst >= best) continue;
        best = inst;
        cam.ok = true;
        cam.x = m["x"];
        cam.y = m["y"];
        cam.zoom = m.count("zoomfactor") && m["zoomfactor"] > 0 ? m["zoomfactor"] : 1.0;
        cam.w = m.count("camerasizex") && m["camerasizex"] > 0 ? m["camerasizex"] : 1920;
        cam.h = m.count("camerasizey") && m["camerasizey"] > 0 ? m["camerasizey"] : 1080;
    }
    return cam;
}

bool parse_clip_data(Reader& r, const Node& n, Clip& c, std::string* err) {
    uint64_t p0 = n.start + 24;
    uint8_t h[12];
    if (n.size < 12 || !r.read(p0, h, 12) || memcmp(h, "FORM", 4) != 0 || memcmp(h + 8, "TVPP", 4) != 0)
        return fail(err, "クリップの中身が FORM TVPP でない");
    uint64_t end = p0 + 8 + be32(h + 4);
    if (end > p0 + n.size) return fail(err, "FORM の大きさが合わない");
    uint64_t pos = p0 + 12;
    Layer* cur = nullptr;
    std::vector<uint8_t> b;
    while (pos + 8 <= end) {
        uint8_t ch[8];
        if (!r.read(pos, ch, 8)) return fail(err, "FORM のチャンクが読めない");
        uint32_t id = be32(ch), sz = be32(ch + 4);
        uint64_t data = pos + 8;
        if (sz > end - data) return fail(err, "FORM のチャンクの大きさが合わない");
        if (id == tag("LNAM")) {
            if (!r.bytes(data, std::min<uint32_t>(sz, 1024), b)) return fail(err, "LNAM が読めない");
            c.layers.emplace_back();
            cur = &c.layers.back();
            size_t z = 0;
            while (z < b.size() && b[z]) z++;
            cur->name.assign((const char*)b.data(), z);
        } else if (id == tag("LRHD") && cur) {
            if (sz < 104 || !r.bytes(data, 104, b)) return fail(err, "LRHD が読めない");
            uint32_t v[26];
            for (int k = 0; k < 26; k++) v[k] = be32(b.data() + 4 * k);
            cur->drawable = true;
            cur->first = (int)v[1];
            cur->last = (int)v[2];
            cur->opacity = (int)std::min<uint32_t>(v[4], 255);
            cur->hidden = (v[7] & 1) != 0;
            cur->pre = (int)(v[11] & 0xffff);
            cur->post = (int)(v[11] >> 16);
            c.frames = std::max(c.frames, cur->last + 1);
        } else if (id == tag("ZCHK") && cur) {
            if (cur->images == 0) {
                cur->img0 = data;
                cur->img0_size = sz;
            }
            cur->images++;
        } else if (id == tag("FCFG")) {
            if (sz > MAX_META || !r.bytes(data, sz, b)) return fail(err, "FCFG が読めない");
            std::string t((const char*)b.data(), b.size());
            if (t.compare(0, 3, "\xef\xbb\xbf") == 0) t.erase(0, 3);
            Camera cam = camera_from_ini(t);
            if (cam.ok) c.cam = cam;
        }
        pos = data + sz + (sz & 1);
    }
    return true;
}

// ---------------------------------------------------------------- 絵（ZCHK）を少しずつほどく
// ZCHK の中身 = [種類 4][ほどいた大きさ 4]['czmp'][詰めた大きさ 4][塊の数 4] と、塊ごとに [100][ほどいた大きさ][詰めた大きさ] + zlib
class ZStream {
public:
    ZStream(Reader& r, uint64_t pos, uint32_t size) : r_(r), pos_(pos), end_(pos + size) {}

    bool open(std::string* err) {
        uint8_t h[20];
        if (end_ - pos_ < 20 || !r_.read(pos_, h, 20) || memcmp(h + 8, "czmp", 4) != 0) return fail(err, "ZCHK の形が違う");
        blocks_ = be32(h + 16);
        pos_ += 20;
        return true;
    }

    // 次の n バイト（足りなければ false）
    bool get(uint8_t* dst, size_t n) {
        while (n) {
            if (rp_ == raw_.size() && !next_block()) return false;
            size_t k = std::min(n, raw_.size() - rp_);
            memcpy(dst, raw_.data() + rp_, k);
            rp_ += k;
            dst += k;
            n -= k;
        }
        return true;
    }

    int getc() {
        if (rp_ == raw_.size() && !next_block()) return -1;
        return raw_[rp_++];
    }

    bool skip(size_t n) {
        while (n) {
            if (rp_ == raw_.size() && !next_block()) return false;
            size_t k = std::min(n, raw_.size() - rp_);
            rp_ += k;
            n -= k;
        }
        return true;
    }

private:
    bool next_block() {
        if (blocks_ == 0 || end_ - pos_ < 12) return false;
        uint8_t h[12];
        if (!r_.read(pos_, h, 12)) return false;
        uint32_t a = be32(h), raw = be32(h + 4), packed = be32(h + 8);
        if (a != 100 || packed > end_ - pos_ - 12 || raw > 64 * 1024 * 1024) return false;
        comp_.resize(packed);
        if (packed && !r_.read(pos_ + 12, comp_.data(), packed)) return false;
        raw_.resize(raw);
        uLongf got = raw;
        if (uncompress(raw_.data(), &got, comp_.data(), packed) != Z_OK || got != raw) return false;
        pos_ += 12 + packed;
        blocks_--;
        rp_ = 0;
        return true;
    }

    Reader& r_;
    uint64_t pos_, end_;
    uint32_t blocks_ = 0;
    std::vector<uint8_t> comp_, raw_;
    size_t rp_ = 0;
};

// 紙の画素を縮小のマス（bin）に足し込む
struct Binner {
    int W, H, w, h;
    std::vector<int> colbin, rowbin;
    std::vector<uint32_t> cnt;   // マスごとの紙の上の画素の数
    std::vector<uint32_t> acc;   // マスごとの B,G,R,A の和（premultiplied）
    int ymin = 0, ymax = -1;     // 使う行の範囲

    void setup(int W_, int H_, int w_, int h_, double x0, double y0, double cw, double ch) {
        W = W_; H = H_; w = w_; h = h_;
        colbin.assign(W, -1);
        rowbin.assign(H, -1);
        std::vector<uint32_t> cc(w, 0), rc(h, 0);
        for (int x = 0; x < W; x++) {
            double u = (x + 0.5 - x0) * w / cw;
            if (u >= 0 && u < w) { colbin[x] = (int)u; cc[colbin[x]]++; }
        }
        ymin = H; ymax = -1;
        for (int y = 0; y < H; y++) {
            double v = (y + 0.5 - y0) * h / ch;
            if (v >= 0 && v < h) {
                rowbin[y] = (int)v; rc[rowbin[y]]++;
                ymin = std::min(ymin, y); ymax = std::max(ymax, y);
            }
        }
        cnt.assign((size_t)w * h, 0);
        for (int j = 0; j < h; j++)
            for (int i = 0; i < w; i++) cnt[(size_t)j * w + i] = cc[i] * rc[j];
        acc.assign((size_t)w * h * 4, 0);
    }
    void clear() { std::fill(acc.begin(), acc.end(), 0); }

    // 行 y の x から n 画素、同じ画素 px（4 バイト）
    void run(int x, int y, int n, const uint8_t* px) {
        int rb = rowbin[y];
        if (rb < 0 || (px[0] | px[1] | px[2] | px[3]) == 0) return;
        uint32_t* row = &acc[(size_t)rb * w * 4];
        for (int i = 0; i < n; i++) {
            int cb = colbin[x + i];
            if (cb < 0) continue;
            uint32_t* a = row + cb * 4;
            a[0] += px[0]; a[1] += px[1]; a[2] += px[2]; a[3] += px[3];
        }
    }
    // 行 y の x から n 画素、ばらばらの画素
    void lit(int x, int y, int n, const uint8_t* px) {
        int rb = rowbin[y];
        if (rb < 0) return;
        uint32_t* row = &acc[(size_t)rb * w * 4];
        for (int i = 0; i < n; i++, px += 4) {
            int cb = colbin[x + i];
            if (cb < 0 || (px[0] | px[1] | px[2] | px[3]) == 0) continue;
            uint32_t* a = row + cb * 4;
            a[0] += px[0]; a[1] += px[1]; a[2] += px[2]; a[3] += px[3];
        }
    }
};

// PackBits（1 画素 4 バイト、c<128 は続く c+1 画素・c>128 は次の画素を 257-c 回・128 は何もしない）を紙の左上から行ごとに
bool decode_dbod(ZStream& zs, Binner& b) {
    int x = 0, y = 0;
    uint8_t px[4 * 128];
    while (y < b.H && y <= b.ymax) {
        int c = zs.getc();
        if (c < 0) return false;
        if (c == 128) continue;
        if (c < 128) {
            int n = c + 1;
            if (!zs.get(px, 4 * n)) return false;
            int i = 0;
            while (i < n && y < b.H) {
                int k = std::min(n - i, b.W - x);
                b.lit(x, y, k, px + 4 * i);
                i += k; x += k;
                if (x == b.W) { x = 0; y++; }
            }
        } else {
            int n = 257 - c;
            if (!zs.get(px, 4)) return false;
            while (n > 0 && y < b.H) {
                int k = std::min(n, b.W - x);
                b.run(x, y, k, px);
                n -= k; x += k;
                if (x == b.W) { x = 0; y++; }
            }
        }
    }
    return true;
}

// PackBits を buf（npx 画素）へ
bool pb_into(ZStream& zs, uint8_t* buf, size_t npx) {
    size_t o = 0;
    uint8_t px[4];
    while (o < npx) {
        int c = zs.getc();
        if (c < 0) return false;
        if (c == 128) continue;
        if (c < 128) {
            size_t n = (size_t)c + 1;
            if (o + n > npx || !zs.get(buf + 4 * o, 4 * n)) return false;
            o += n;
        } else {
            size_t n = 257 - (size_t)c;
            if (o + n > npx || !zs.get(px, 4)) return false;
            for (size_t i = 0; i < n; i++) memcpy(buf + 4 * (o + i), px, 4);
            o += n;
        }
    }
    return true;
}

// SRAW（64 px のタイル）を紙ぜんぶの絵にほどいて足す。1 枚目が SRAW のことはふつう無い（念のため）
bool decode_sraw(ZStream& zs, Binner& b) {
    uint8_t h[8];
    if (!zs.get(h, 8)) return false;
    uint32_t kind = be32(h), L = be32(h + 4);
    if (kind != 64) return false;
    if (!zs.skip(L)) return false;
    uint8_t t4[4];
    if (!zs.get(t4, 4)) return false;
    int ntx = (b.W + TILE - 1) / TILE, nty = (b.H + TILE - 1) / TILE;
    if (be32(t4) != (uint32_t)(ntx * nty)) return false;
    uint64_t bytes = (uint64_t)b.W * b.H * 4;
    if (bytes > (sizeof(void*) == 8 ? (uint64_t)1 << 30 : (uint64_t)96 << 20)) return false;
    std::vector<uint8_t> img((size_t)bytes, 0), tile(TILE * TILE * 4);
    size_t stride = (size_t)b.W * 4;
    for (int t = 0; t < ntx * nty; t++) {
        int ty = t / ntx, tx = t % ntx;
        int x0 = tx * TILE, y0 = ty * TILE;
        int tw = std::min(TILE, b.W - x0), th = std::min(TILE, b.H - y0);
        if (!zs.get(t4, 4)) return false;
        uint32_t ln = be32(t4);
        if (ln == 0) {
            uint8_t ar[8];
            if (!zs.get(ar, 8)) return false;
            uint32_t a = be32(ar), ref = be32(ar + 4);
            if (a != 0 || ref >= (uint32_t)t) return false;
            int sy = ref / ntx, sx = ref % ntx;
            if (std::min(TILE, b.W - sx * TILE) != tw || std::min(TILE, b.H - sy * TILE) != th) return false;   // 大きさの違うタイルは指さない
            for (int r = 0; r < th; r++)
                memcpy(&img[(y0 + r) * stride + x0 * 4], &img[(sy * TILE + r) * stride + sx * TILE * 4], tw * 4);
        } else {
            if (!pb_into(zs, tile.data(), (size_t)tw * th)) return false;
            for (int r = 0; r < th; r++) memcpy(&img[(y0 + r) * stride + x0 * 4], &tile[r * tw * 4], tw * 4);
        }
    }
    for (int y = b.ymin; y <= b.ymax; y++) b.lit(0, y, b.W, &img[y * stride]);
    return true;
}

}  // namespace

std::string utf8(const std::u16string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        uint32_t c = s[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < s.size() && s[i + 1] >= 0xdc00 && s[i + 1] < 0xe000) {
            c = 0x10000 + ((c - 0xd800) << 10) + (s[i + 1] - 0xdc00);
            i++;
        }
        if (c < 0x80) o += (char)c;
        else if (c < 0x800) { o += (char)(0xc0 | c >> 6); o += (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { o += (char)(0xe0 | c >> 12); o += (char)(0x80 | (c >> 6 & 63)); o += (char)(0x80 | (c & 63)); }
        else { o += (char)(0xf0 | c >> 18); o += (char)(0x80 | (c >> 12 & 63)); o += (char)(0x80 | (c >> 6 & 63)); o += (char)(0x80 | (c & 63)); }
    }
    return o;
}

bool parse(Source& src, Project& out, std::string* err) {
    Reader r(src);
    std::vector<Node> top;
    if (!children(r, 0, r.size(), top, err)) return false;
    const Node* proj = nullptr;
    for (auto& n : top)
        if (n.kind == PROJECT) proj = &n;
    if (!proj) return fail(err, ".tvpp の作品のチャンクがない");
    std::vector<Node> pc;
    if (!children(r, proj->start + 24, proj->start + 24 + proj->size, pc, err)) return false;
    std::vector<uint8_t> b;
    for (auto& n : pc) {
        if (n.kind == KV_PROJECT) {
            KV kv;
            if (n.size > MAX_META || !r.bytes(n.start + 24, (size_t)n.size, b) || !kv_decode(b, kv)) return fail(err, "作品の設定が読めない");
            out.width = kv_int(kv, "Width", 0);
            out.height = kv_int(kv, "Height", 0);
        }
    }
    if (out.width <= 0 || out.height <= 0 || out.width > 32768 || out.height > 32768) return fail(err, "紙の大きさが読めない");
    for (auto& s : pc) {
        if (s.kind != SCENE) continue;
        std::vector<Node> sc;
        if (!children(r, s.start + 24, s.start + 24 + s.size, sc, err)) return false;
        for (auto& c : sc) {
            if (c.kind != CLIP) continue;
            std::vector<Node> cc;
            if (!children(r, c.start + 24, c.start + 24 + c.size, cc, err)) return false;
            Clip clip;
            const Node* data = nullptr;
            for (auto& x : cc) {
                if (x.kind == KV_CLIP) {
                    KV kv;
                    if (x.size > MAX_META || !r.bytes(x.start + 24, (size_t)x.size, b) || !kv_decode(b, kv)) return fail(err, "クリップの設定が読めない");
                    if (const std::u16string* nm = kv_get(kv, "Name")) clip.name = *nm;
                    clip.hidden = kv_int(kv, "Hidden", 0) != 0;
                } else if (x.kind == CLIP_DATA) {
                    data = &x;
                }
            }
            if (!data) continue;
            if (!parse_clip_data(r, *data, clip, err)) return false;
            out.clips.push_back(std::move(clip));
        }
    }
    return true;
}

bool render_clip(Source& src, const Project& p, const Clip& c, uint8_t* out, int w, int h, int stride, std::string* err) {
    if (w <= 0 || h <= 0) return fail(err, "大きさが 0");
    Reader r(src);
    double x0 = 0, y0 = 0, cw = p.width, ch = p.height;
    if (c.cam.ok) {
        cw = c.cam.w * c.cam.zoom;
        ch = c.cam.h * c.cam.zoom;
        x0 = c.cam.x - cw / 2;
        y0 = c.cam.y - ch / 2;
    }
    Binner b;
    b.setup(p.width, p.height, w, h, x0, y0, cw, ch);
    size_t nb = (size_t)w * h;
    std::vector<float> res(nb * 3, 255.0f);   // 白い紙
    for (size_t li = c.layers.size(); li-- > 0;) {   // 下から
        const Layer& l = c.layers[li];
        if (!l.drawable || l.hidden || l.images == 0 || l.opacity == 0) continue;
        if (l.first > 0 && l.pre == 0) continue;   // 1 コマ目にはまだ無い
        if (b.ymax < b.ymin) break;
        b.clear();
        ZStream zs(r, l.img0, l.img0_size);
        uint8_t hd[8];
        if (!zs.open(nullptr) || !zs.get(hd, 8)) continue;
        bool ok = false;
        if (memcmp(hd, "DBOD", 4) == 0) ok = decode_dbod(zs, b);
        else if (memcmp(hd, "SRAW", 4) == 0) ok = decode_sraw(zs, b);
        if (!ok) continue;   // 読めない絵はとばす（ほかのレイヤーは出す）
        float op = l.opacity / 255.0f;
        for (size_t i = 0; i < nb; i++) {
            uint32_t n = b.cnt[i];
            const uint32_t* a = &b.acc[i * 4];
            if (!n || !a[3]) continue;
            float k = op / n;
            float sa = a[3] * k / 255.0f;
            float* o = &res[i * 3];
            o[0] = a[0] * k + o[0] * (1 - sa);
            o[1] = a[1] * k + o[1] * (1 - sa);
            o[2] = a[2] * k + o[2] * (1 - sa);
        }
    }
    // 紙の外にはみ出したマス（画素の無いマス）は白のまま。縮めずに大きくするときの空きは左か上のマスで埋める
    for (int j = 0; j < h; j++) {
        uint8_t* row = out + (size_t)j * stride;
        for (int i = 0; i < w; i++) {
            size_t k = (size_t)j * w + i;
            const float* o = &res[k * 3];
            if (b.cnt[k] == 0 && cw < w) {
                if (i > 0) { memcpy(row + 4 * i, row + 4 * (i - 1), 4); continue; }
                if (j > 0) { memcpy(row, out + (size_t)(j - 1) * stride, 4); continue; }
            }
            for (int q = 0; q < 3; q++) row[4 * i + q] = (uint8_t)std::min(255.0f, std::max(0.0f, o[q] + 0.5f));
            row[4 * i + 3] = 255;
        }
    }
    return true;
}

Layout layout(int n, double aspect, int maxw, int maxh) {
    Layout L;
    if (n <= 0 || maxw <= 0 || maxh <= 0) return L;
    if (!(aspect > 0.1 && aspect < 10)) aspect = 16.0 / 9.0;
    L.gap = n > 1 ? std::max(1, std::min(maxw, maxh) / 128) : 0;
    int bestc = 1;
    double bestw = -1;
    for (int c = 1; c <= n; c++) {
        int r = (n + c - 1) / c;
        double wc = (double)(maxw - (c - 1) * L.gap) / c;
        double hr = (double)(maxh - (r - 1) * L.gap) / r;
        double cw = std::min(wc, hr * aspect);
        if (cw > bestw + 1e-9) { bestw = cw; bestc = c; }
    }
    int c = bestc, r = (n + c - 1) / c;
    int cw = std::max(1, (int)std::floor(bestw));
    int chh = std::max(1, std::min((int)std::lround(cw / aspect), (maxh - (r - 1) * L.gap) / r));   // 丸めで maxh を越えない
    L.width = c * cw + (c - 1) * L.gap;
    L.height = r * chh + (r - 1) * L.gap;
    for (int i = 0; i < n; i++) L.cells.push_back(Cell{(i % c) * (cw + L.gap), (i / c) * (chh + L.gap), cw, chh, i});
    return L;
}

}  // namespace tvpp
