// 動作確認用（Linux でも Windows でも動く）
//   tvpthumb_cli FILE.tvpp OUT.png [大きさ=512]   クリップの一覧と、並べた絵（字なし）を PNG に書く
//   tvpthumb_cli frames FILE.tvpp 幅 高さ          表示のクリップの全コマを順に描き、BGRA を標準出力へ（ffmpeg -f rawvideo で見る）
//   tvpthumb_cli play FILE.tvpp 幅 高さ [回数=1]    再生と同じ道（先読みのスレッド）で全コマを取り、BGRA を標準出力へ
#include "../src/play.h"
#include "../src/tvpp.h"

#include <zlib.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

struct FileSource : tvpp::Source {
    FILE* f;
    uint64_t sz;
    explicit FileSource(FILE* f_) : f(f_) {
        fseeko(f, 0, SEEK_END);
        sz = (uint64_t)ftello(f);
    }
    uint64_t size() override { return sz; }
    uint64_t calls = 0, bytes = 0;   // 読んだ回数と量（大きな .tvpp で読みすぎていないか見る）
    bool read(uint64_t off, void* buf, size_t n) override {
        calls++;
        bytes += n;
        if (fseeko(f, (off_t)off, SEEK_SET) != 0) return false;
        return fread(buf, 1, n, f) == n;
    }
};

static void put32(std::vector<uint8_t>& v, uint32_t x) {
    for (int i = 3; i >= 0; i--) v.push_back((uint8_t)(x >> (8 * i)));
}

static void chunk(FILE* f, const char* t, const std::vector<uint8_t>& d) {
    std::vector<uint8_t> h;
    put32(h, (uint32_t)d.size());
    fwrite(h.data(), 1, 4, f);
    std::vector<uint8_t> td(t, t + 4);
    td.insert(td.end(), d.begin(), d.end());
    fwrite(td.data(), 1, td.size(), f);
    std::vector<uint8_t> c;
    put32(c, (uint32_t)crc32(0, td.data(), (uInt)td.size()));
    fwrite(c.data(), 1, 4, f);
}

// BGRA（premultiplied）→ RGBA の PNG
static bool write_png(const char* path, const uint8_t* bgra, int w, int h) {
    std::vector<uint8_t> raw;
    raw.reserve((size_t)(w * 4 + 1) * h);
    for (int y = 0; y < h; y++) {
        raw.push_back(0);
        for (int x = 0; x < w; x++) {
            const uint8_t* p = bgra + ((size_t)y * w + x) * 4;
            uint8_t a = p[3];
            auto un = [a](uint8_t c) { return a == 0 ? 0 : (uint8_t)std::min(255, (c * 255 + a / 2) / a); };
            raw.push_back(un(p[2])); raw.push_back(un(p[1])); raw.push_back(un(p[0])); raw.push_back(a);
        }
    }
    uLongf n = compressBound((uLong)raw.size());
    std::vector<uint8_t> z(n);
    if (compress2(z.data(), &n, raw.data(), (uLong)raw.size(), 6) != Z_OK) return false;
    z.resize(n);
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    std::vector<uint8_t> ih;
    put32(ih, (uint32_t)w); put32(ih, (uint32_t)h);
    ih.push_back(8); ih.push_back(6); ih.push_back(0); ih.push_back(0); ih.push_back(0);
    chunk(f, "IHDR", ih);
    chunk(f, "IDAT", z);
    chunk(f, "IEND", {});
    fclose(f);
    return true;
}

static int frames(const char* path, int w, int h) {
    FILE* f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "open failed\n"); return 1; }
    FileSource src(f);
    tvpp::Project p;
    std::string err;
    if (!tvpp::parse(src, p, &err)) { fprintf(stderr, "parse: %s\n", err.c_str()); return 1; }
    std::vector<uint8_t> img((size_t)w * h * 4);
    auto t0 = std::chrono::steady_clock::now();
    int n = 0;
    for (auto& c : p.clips) {
        if (c.hidden) continue;
        auto c0 = std::chrono::steady_clock::now();
        for (int k = 0; k < c.frames; k++) {
            if (!tvpp::render_frame(src, p, c, k, img.data(), w, h, w * 4, &err)) { fprintf(stderr, "render: %s\n", err.c_str()); return 1; }
            fwrite(img.data(), 1, img.size(), stdout);
            n++;
        }
        fprintf(stderr, "%s %d frames %.0f ms\n", tvpp::utf8(c.name).c_str(), c.frames,
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count());
    }
    fprintf(stderr, "%d frames %.0f ms\n", n, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return 0;
}

// 先読みのスレッドが同時に読むので、読みごとに開き直さず pread 相当で読む
struct PFileSource : tvpp::Source {
    FILE* f;
    uint64_t sz;
    std::mutex m;
    explicit PFileSource(FILE* f_) : f(f_) {
        fseeko(f, 0, SEEK_END);
        sz = (uint64_t)ftello(f);
    }
    ~PFileSource() { fclose(f); }
    uint64_t size() override { return sz; }
    bool read(uint64_t off, void* buf, size_t n) override {
        std::lock_guard<std::mutex> g(m);
        if (fseeko(f, (off_t)off, SEEK_SET) != 0) return false;
        return fread(buf, 1, n, f) == n;
    }
};

static int play(const char* path, int w, int h, int loops) {
    FILE* f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "open failed\n"); return 1; }
    auto t0 = std::chrono::steady_clock::now();
    tvpp::Player pl(std::unique_ptr<tvpp::Source>(new PFileSource(f)), false);
    std::string err;
    if (!pl.open(&err)) { fprintf(stderr, "open: %s\n", err.c_str()); return 1; }
    pl.set_size(w, h);
    auto ms = [&]() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); };
    fprintf(stderr, "open %.0f ms, %d frames, %zu cuts, fps %.2f\n", ms(), pl.count(), pl.cuts().size(), pl.fps());
    std::vector<uint8_t> out((size_t)w * h * 4);
    for (int loop = 0; loop < loops; loop++) {
        double l0 = ms();
        int waited = 0;
        for (int g = 0; g < pl.count(); g++) {
            pl.play_from(g);
            auto fr = pl.get(g, false);
            if (!fr) { waited++; fr = pl.get(g, true); }
            if (!fr) { fprintf(stderr, "frame %d failed\n", g); return 1; }
            if (g == 0 && loop == 0) fprintf(stderr, "first frame %.0f ms\n", ms());
            // 枠の大きさがカットで違うときは左上に置く
            std::fill(out.begin(), out.end(), 0);
            for (int y = 0; y < fr->h && y < h; y++) memcpy(&out[(size_t)y * w * 4], &fr->px[(size_t)y * fr->w * 4], (size_t)std::min(w, fr->w) * 4);
            if (loop == 0) fwrite(out.data(), 1, out.size(), stdout);
        }
        fprintf(stderr, "loop %d: %.0f ms, not ready %d of %d\n", loop, ms() - l0, waited, pl.count());
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc >= 5 && strcmp(argv[1], "frames") == 0) return frames(argv[2], atoi(argv[3]), atoi(argv[4]));
    if (argc >= 5 && strcmp(argv[1], "play") == 0) return play(argv[2], atoi(argv[3]), atoi(argv[4]), argc > 5 ? atoi(argv[5]) : 1);
    if (argc < 3) {
        fprintf(stderr, "usage: %s FILE.tvpp OUT.png [size]\n", argv[0]);
        return 2;
    }
    int size = argc > 3 ? atoi(argv[3]) : 512;
    FILE* f = fopen(argv[1], "rb");
    if (!f) { fprintf(stderr, "open failed\n"); return 1; }
    FileSource src(f);
    auto t0 = std::chrono::steady_clock::now();
    tvpp::Project p;
    std::string err;
    if (!tvpp::parse(src, p, &err)) { fprintf(stderr, "parse: %s\n", err.c_str()); return 1; }
    auto t1 = std::chrono::steady_clock::now();
    uint64_t pc = src.calls, pb = src.bytes;
    std::vector<const tvpp::Clip*> vis;
    for (auto& c : p.clips) {
        printf("clip %s hidden=%d frames=%d cam=%d (%.1f,%.1f z%.3f %gx%g)\n", tvpp::utf8(c.name).c_str(), c.hidden, c.frames,
               c.cam.ok, c.cam.x, c.cam.y, c.cam.zoom, c.cam.w, c.cam.h);
        for (auto& l : c.layers)
        {
            int same = 0;
            for (auto& im : l.images) same += im.same;
            printf("   layer %-24s draw=%d hid=%d op=%3d first=%d last=%d pre=%d post=%d images=%zu same=%d\n", l.name.c_str(), l.drawable,
                   l.hidden, l.opacity, l.first, l.last, l.pre, l.post, l.images.size(), same);
        }
        if (!c.hidden) vis.push_back(&c);
    }
    double aspect = vis.empty() || !vis[0]->cam.ok ? (double)p.width / p.height : vis[0]->cam.w / vis[0]->cam.h;
    tvpp::Layout L = tvpp::layout((int)vis.size(), aspect, size, size);
    std::vector<uint8_t> img((size_t)L.width * L.height * 4, 0);
    for (auto& cell : L.cells) {
        if (!tvpp::render_clip(src, p, *vis[cell.clip], &img[((size_t)cell.y * L.width + cell.x) * 4], cell.w, cell.h, L.width * 4, &err))
            fprintf(stderr, "render %d: %s\n", cell.clip, err.c_str());
    }
    auto t2 = std::chrono::steady_clock::now();
    printf("paper %dx%d clips %zu layout %dx%d cells %zu parse %.0f ms render %.0f ms\n", p.width, p.height, vis.size(), L.width, L.height,
           L.cells.size(), std::chrono::duration<double, std::milli>(t1 - t0).count(), std::chrono::duration<double, std::milli>(t2 - t1).count());
    printf("read: parse %llu calls %.1f MB, render %llu calls %.1f MB, file %.1f MB\n", (unsigned long long)pc, pb / 1048576.0,
           (unsigned long long)(src.calls - pc), (src.bytes - pb) / 1048576.0, src.sz / 1048576.0);
    if (!write_png(argv[2], img.data(), L.width, L.height)) { fprintf(stderr, "png write failed\n"); return 1; }
    return 0;
}
