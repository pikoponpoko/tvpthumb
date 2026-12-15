// TVPaint 12.1 の .tvpp を読み、各クリップの 1 コマ目をカメラの枠で縮小した絵を並べる（サムネイル用）。
// Windows に頼らない部分（読み・ほどき・重ね・並べ方）。
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace tvpp {

// 読み元（ファイル・IStream）。read は n バイトちょうど読めたときだけ true
struct Source {
    virtual ~Source() {}
    virtual uint64_t size() = 0;
    virtual bool read(uint64_t off, void* buf, size_t n) = 0;
};

struct Layer {
    std::string name;          // UTF-8
    bool drawable = false;     // LRHD がある（Camera Layer は LRCA）
    bool hidden = false;
    int opacity = 255;         // 0〜255
    int first = 0, last = 0;   // 絵のあるコマ
    int pre = 0, post = 0;     // 前後のふるまい（0 なし・1 繰り返し・2 往復・3 止める）
    uint64_t img0 = 0;         // 1 枚目の ZCHK の中身の位置
    uint32_t img0_size = 0;
    int images = 0;
};

struct Camera {
    bool ok = false;
    double x = 0, y = 0, zoom = 1, w = 1920, h = 1080;   // 紙の上の中心と、枠 = w×zoom・h×zoom
};

struct Clip {
    std::u16string name;
    bool hidden = false;
    int frames = 0;
    std::vector<Layer> layers;   // 上から順
    Camera cam;                  // 1 コマ目のカメラ
};

struct Project {
    int width = 0, height = 0;
    std::vector<Clip> clips;
};

bool parse(Source& src, Project& out, std::string* err);

// 1 コマ目を TVPaint で見えるとおりに（表示のレイヤー・不透明度・白の紙）重ね、カメラの枠を w×h に縮める。
// out は BGRA（不透明）、stride バイトごとの行
bool render_clip(Source& src, const Project& p, const Clip& c, uint8_t* out, int w, int h, int stride, std::string* err);

struct Cell { int x, y, w, h, clip; };
struct Layout { int width = 0, height = 0, gap = 0; std::vector<Cell> cells; };

// n 枚を maxw×maxh に並べる（枠の縦横比 aspect = 幅 / 高さ）。いちばん大きく並ぶ列の数を選ぶ
Layout layout(int n, double aspect, int maxw, int maxh);

std::string utf8(const std::u16string& s);

}  // namespace tvpp
