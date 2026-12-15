// 動作確認用: .tvpp のクリップの一覧と、並べた絵（字なし）を PNG に書く。Linux でも Windows でも動く
//   tvpthumb_cli FILE.tvpp OUT.png [大きさ=512]
#include "../src/tvpp.h"

#include <zlib.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

int main(int argc, char** argv) {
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
            printf("   layer %-24s draw=%d hid=%d op=%3d first=%d last=%d pre=%d post=%d images=%d img0=%llu/%u\n", l.name.c_str(), l.drawable,
                   l.hidden, l.opacity, l.first, l.last, l.pre, l.post, l.images, (unsigned long long)l.img0, l.img0_size);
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
