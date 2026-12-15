// .tvpp を読んでコマの絵を作る（tvpp.h）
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

// FCFG（UTF-8 の ini）の [cameradata] の mpoints（カメラのキー）
std::vector<CameraKey> keys_from_ini(const std::string& t) {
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
        std::string key = line.substr(d1 + 1, eq - d1 - 1);
        if (key.find('-') != std::string::npos) continue;   // 速さの曲線（positionprofile-point-…）は使わない
        pts[atoi(line.substr(8, d1 - 8).c_str())][key] = atof(line.c_str() + eq + 1);
    }
    std::vector<CameraKey> keys;
    for (auto& kv : pts) {
        auto& m = kv.second;
        if (!m.count("x") || !m.count("y")) continue;
        CameraKey k;
        k.instant = m.count("instant") ? m["instant"] : 0;
        k.cam.ok = true;
        k.cam.x = m["x"];
        k.cam.y = m["y"];
        k.cam.zoom = m.count("zoomfactor") && m["zoomfactor"] > 0 ? m["zoomfactor"] : 1.0;
        k.cam.w = m.count("camerasizex") && m["camerasizex"] > 0 ? m["camerasizex"] : 1920;
        k.cam.h = m.count("camerasizey") && m["camerasizey"] > 0 ? m["camerasizey"] : 1080;
        keys.push_back(k);
    }
    std::stable_sort(keys.begin(), keys.end(), [](const CameraKey& a, const CameraKey& b) { return a.instant < b.instant; });
    return keys;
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
        } else if (id == tag("ZCHK") && cur) {
            // 中身の頭 = [DBOD か SRAW][ほどいた大きさ - 8]。SRAW で 12 なら「前と同じ」
            Image im;
            im.pos = data;
            im.size = sz;
            uint8_t zh[8];
            if (sz >= 8 && r.read(data, zh, 8)) im.same = memcmp(zh, "SRAW", 4) == 0 && be32(zh + 4) == 12 && !cur->images.empty();
            cur->images.push_back(im);
        } else if (id == tag("FRAT") && sz >= 4) {
            if (!r.bytes(data, 4, b)) return fail(err, "FRAT が読めない");
            uint32_t v = be32(b.data());
            if (v >= 1000 && v <= 240000) c.fps = v / 1000.0;
        } else if (id == tag("FCFG")) {
            if (sz > MAX_META || !r.bytes(data, sz, b)) return fail(err, "FCFG が読めない");
            std::string t((const char*)b.data(), b.size());
            if (t.compare(0, 3, "\xef\xbb\xbf") == 0) t.erase(0, 3);
            c.keys = keys_from_ini(t);
        }
        pos = data + sz + (sz & 1);
    }
    for (auto& l : c.layers) {
        if (!l.drawable) continue;
        l.canon.resize(l.images.size());
        for (size_t k = 0; k < l.images.size(); k++) l.canon[k] = l.images[k].same && k > 0 ? l.canon[k - 1] : (int)k;
        if (!l.images.empty()) c.frames = std::max(c.frames, l.first + (int)l.images.size());
    }
    c.cam = camera_at(c, 0);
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
    int xmin = 0, xmax = -1;     // 使う列の範囲
    bool any = false;            // 透明でない画素があった
    bool magnify = false;        // 枠が w×h より小さい（マスに画素の無い所ができる）

    void setup(int W_, int H_, int w_, int h_, const Rect& r) {
        W = W_; H = H_; w = w_; h = h_;
        colbin.assign(W, -1);
        rowbin.assign(H, -1);
        std::vector<uint32_t> cc(w, 0), rc(h, 0);
        xmin = W; xmax = -1;
        for (int x = 0; x < W; x++) {
            double u = (x + 0.5 - r.x) * w / r.w;
            if (u >= 0 && u < w) {
                colbin[x] = (int)u; cc[colbin[x]]++;
                xmin = std::min(xmin, x); xmax = std::max(xmax, x);
            }
        }
        ymin = H; ymax = -1;
        for (int y = 0; y < H; y++) {
            double v = (y + 0.5 - r.y) * h / r.h;
            if (v >= 0 && v < h) {
                rowbin[y] = (int)v; rc[rowbin[y]]++;
                ymin = std::min(ymin, y); ymax = std::max(ymax, y);
            }
        }
        cnt.assign((size_t)w * h, 0);
        for (int j = 0; j < h; j++)
            for (int i = 0; i < w; i++) cnt[(size_t)j * w + i] = cc[i] * rc[j];
        acc.assign((size_t)w * h * 4, 0);
        any = false;
        magnify = r.w < w || r.h < h;
    }
    bool empty_view() const { return ymax < ymin || xmax < xmin; }

    // 行 y の x から n 画素、同じ画素 px（4 バイト）
    void run(int x, int y, int n, const uint8_t* px) {
        int rb = rowbin[y];
        if (rb < 0 || (px[0] | px[1] | px[2] | px[3]) == 0) return;
        int x1 = std::min(x + n, xmax + 1);
        x = std::max(x, xmin);
        if (x >= x1) return;
        any = true;
        uint32_t* row = &acc[(size_t)rb * w * 4];
        for (; x < x1; x++) {
            uint32_t* a = row + colbin[x] * 4;
            a[0] += px[0]; a[1] += px[1]; a[2] += px[2]; a[3] += px[3];
        }
    }
    // 行 y の x から n 画素、ばらばらの画素
    void lit(int x, int y, int n, const uint8_t* px) {
        int rb = rowbin[y];
        if (rb < 0) return;
        int x1 = std::min(x + n, xmax + 1);
        int x0 = std::max(x, xmin);
        if (x0 >= x1) return;
        px += 4 * (x0 - x);
        uint32_t* row = &acc[(size_t)rb * w * 4];
        for (x = x0; x < x1; x++, px += 4) {
            if ((px[0] | px[1] | px[2] | px[3]) == 0) continue;
            any = true;
            uint32_t* a = row + colbin[x] * 4;
            a[0] += px[0]; a[1] += px[1]; a[2] += px[2]; a[3] += px[3];
        }
    }
    // マスの平均を 8 ビットに。紙の外のマス（画素なし）は透明。拡大のときの空きは左か上のマスで埋める
    void result(std::vector<uint8_t>& out) const {
        out.assign((size_t)w * h * 4, 0);
        for (int j = 0; j < h; j++) {
            for (int i = 0; i < w; i++) {
                size_t k = (size_t)j * w + i;
                uint32_t n = cnt[k];
                uint8_t* o = &out[k * 4];
                if (!n) {
                    if (magnify && i > 0) memcpy(o, o - 4, 4);
                    else if (magnify && j > 0) memcpy(o, o - (size_t)w * 4, 4);
                    continue;
                }
                const uint32_t* a = &acc[k * 4];
                for (int q = 0; q < 4; q++) o[q] = (uint8_t)((a[q] + n / 2) / n);
            }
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

// SRAW（64 px のタイル）。タイルごとにマスへ足す。同じ中身のタイルは [0][0][番号] で前のタイルを指す
// （ふつうはすぐ前の並びの頭。それ以外を指すときだけ、指された所を読み直さず紙ぜんぶの絵を持つ）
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
    std::vector<uint8_t> tile(TILE * TILE * 4);
    std::vector<std::vector<uint8_t>> kept;   // 指されたことのあるタイル（番号 → 画素）
    std::map<int, size_t> kept_at;
    int last = -1;                            // いま tile に入っているタイルの番号
    for (int t = 0; t < ntx * nty; t++) {
        int ty = t / ntx, tx = t % ntx;
        int x0 = tx * TILE, y0 = ty * TILE;
        int tw = std::min(TILE, b.W - x0), th = std::min(TILE, b.H - y0);
        if (!zs.get(t4, 4)) return false;
        uint32_t ln = be32(t4);
        const uint8_t* src = nullptr;
        if (ln == 0) {
            uint8_t ar[8];
            if (!zs.get(ar, 8)) return false;
            uint32_t a = be32(ar), ref = be32(ar + 4);
            if (a != 0 || ref >= (uint32_t)t) return false;
            int sy = ref / ntx, sx = ref % ntx;
            if (std::min(TILE, b.W - sx * TILE) != tw || std::min(TILE, b.H - sy * TILE) != th) return false;   // 大きさの違うタイルは指さない
            if ((int)ref == last) src = tile.data();
            else if (kept_at.count((int)ref)) src = kept[kept_at[(int)ref]].data();
            else return false;
        } else {
            if (!pb_into(zs, tile.data(), (size_t)tw * th)) return false;
            last = t;
            src = tile.data();
            // 次のタイルが指すかもしれないので、並びの頭は写して残す（数枚に限る）
            if (kept.size() < 64) {
                kept_at[t] = kept.size();
                kept.emplace_back(tile.begin(), tile.begin() + (size_t)tw * th * 4);
            }
        }
        if (y0 > b.ymax || y0 + th <= b.ymin) continue;
        for (int r = 0; r < th; r++) b.lit(x0, y0 + r, tw, src + (size_t)r * tw * 4);
    }
    return true;
}

// 1 枚の絵の ZCHK をまとめて読んだもの（塊ごとに読むより読みの回数がずっと少ない。IStream 越しでは 1 回ごとに往復がある）
struct SpanSource : Source {
    uint64_t base = 0;
    std::vector<uint8_t> buf;
    uint64_t size() override { return base + buf.size(); }
    bool read(uint64_t off, void* dst, size_t n) override {
        if (off < base || off - base > buf.size() || n > buf.size() - (off - base)) return false;
        memcpy(dst, buf.data() + (off - base), n);
        return true;
    }
};

bool decode_into(Reader& r, const Image& img, Binner& b) {
    ZStream zs(r, img.pos, img.size);
    uint8_t hd[8];
    if (!zs.open(nullptr) || !zs.get(hd, 8)) return false;
    if (memcmp(hd, "DBOD", 4) == 0) return decode_dbod(zs, b);
    if (memcmp(hd, "SRAW", 4) == 0) return decode_sraw(zs, b);
    return false;
}

int wrap(int k, int n) { return ((k % n) + n) % n; }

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
            if (const std::u16string* fr = kv_get(kv, "FrameRate")) {
                double f = atof(utf8(*fr).c_str());
                if (f >= 1 && f <= 240) out.fps = f;
            }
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

int image_at(const Layer& l, int frame) {
    int n = (int)l.images.size();
    if (n == 0) return -1;
    int k = frame - l.first;
    if (k >= 0 && k < n) return k;
    int how = k < 0 ? l.pre : l.post;
    switch (how) {
        case 1: return wrap(k, n);                                   // 繰り返し
        case 2: {                                                    // 往復
            if (n == 1) return 0;
            int m = wrap(k, 2 * n - 2);
            return m < n ? m : 2 * n - 2 - m;
        }
        case 3: return k < 0 ? 0 : n - 1;                            // 止める
        default: return -1;
    }
}

Camera camera_at(const Clip& c, double frame) {
    if (c.keys.empty()) return Camera();
    if (frame <= c.keys.front().instant) return c.keys.front().cam;
    if (frame >= c.keys.back().instant) return c.keys.back().cam;
    size_t i = 1;
    while (i < c.keys.size() && c.keys[i].instant < frame) i++;
    const CameraKey& a = c.keys[i - 1];
    const CameraKey& b = c.keys[i];
    double span = b.instant - a.instant;
    double t = span > 0 ? (frame - a.instant) / span : 1.0;
    Camera m = a.cam;
    m.x = a.cam.x + (b.cam.x - a.cam.x) * t;
    m.y = a.cam.y + (b.cam.y - a.cam.y) * t;
    m.zoom = a.cam.zoom + (b.cam.zoom - a.cam.zoom) * t;
    m.w = a.cam.w + (b.cam.w - a.cam.w) * t;
    m.h = a.cam.h + (b.cam.h - a.cam.h) * t;
    return m;
}

Rect frame_rect(const Project& p, const Camera& cam) {
    Rect r;
    if (!cam.ok) {
        r.w = p.width;
        r.h = p.height;
        return r;
    }
    // 1/64 px にそろえる（キーの値の端数でコマごとにずれないように。同じ絵のコマをまとめるときもこの値でくらべる）
    auto q = [](double v) { return std::round(v * 64) / 64; };
    r.w = q(cam.w * cam.zoom);
    r.h = q(cam.h * cam.zoom);
    r.x = q(cam.x - r.w / 2);
    r.y = q(cam.y - r.h / 2);
    return r;
}

bool decode_scaled(Source& src, const Project& p, const Image& img, const Rect& rc, int w, int h, std::vector<uint8_t>& out, bool* empty,
                   std::string* err) {
    if (empty) *empty = true;
    if (w <= 0 || h <= 0) return fail(err, "大きさが 0");
    Binner b;
    b.setup(p.width, p.height, w, h, rc);
    if (b.empty_view()) {
        out.clear();
        return true;
    }
    bool ok;
    if (img.size <= (32u << 20)) {
        SpanSource span;
        span.base = img.pos;
        span.buf.resize(img.size);
        if (!src.read(img.pos, span.buf.data(), img.size)) return fail(err, "絵が読めない");
        Reader sr(span);
        ok = decode_into(sr, img, b);
    } else {
        Reader r(src);
        ok = decode_into(r, img, b);
    }
    if (!ok) return fail(err, "絵が読めない");
    if (!b.any) {
        out.clear();
        return true;
    }
    b.result(out);
    if (empty) *empty = false;
    return true;
}

bool render_frame(Source& src, const Project& p, const Clip& c, int frame, uint8_t* out, int w, int h, int stride, std::string* err) {
    if (w <= 0 || h <= 0) return fail(err, "大きさが 0");
    Rect rc = frame_rect(p, camera_at(c, frame));
    size_t nb = (size_t)w * h;
    std::vector<float> res(nb * 3, 255.0f);   // 白い紙
    std::vector<uint8_t> img;
    for (size_t li = c.layers.size(); li-- > 0;) {   // 下から
        const Layer& l = c.layers[li];
        if (!l.drawable || l.hidden || l.opacity == 0) continue;
        int k = image_at(l, frame);
        if (k < 0) continue;
        bool empty = true;
        if (!decode_scaled(src, p, l.images[l.canon[k]], rc, w, h, img, &empty, nullptr) || empty) continue;   // 読めない絵はとばす
        float op = l.opacity / 255.0f;
        for (size_t i = 0; i < nb; i++) {
            const uint8_t* a = &img[i * 4];
            if (!a[3]) continue;
            float sa = a[3] * op / 255.0f;
            float* o = &res[i * 3];
            o[0] = a[0] * op + o[0] * (1 - sa);
            o[1] = a[1] * op + o[1] * (1 - sa);
            o[2] = a[2] * op + o[2] * (1 - sa);
        }
    }
    for (int j = 0; j < h; j++) {
        uint8_t* row = out + (size_t)j * stride;
        for (int i = 0; i < w; i++) {
            const float* o = &res[((size_t)j * w + i) * 3];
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
