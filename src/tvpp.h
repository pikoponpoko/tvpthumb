// TVPaint 12.1 の .tvpp を読み、クリップのコマをカメラの枠で縮小した絵にする（サムネイル・再生用）。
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

// 1 コマ分の絵（ZCHK の中身の位置）
struct Image {
    uint64_t pos = 0;
    uint32_t size = 0;
    bool same = false;   // 前のコマと同じ絵（SRAW の 6）
};

struct Layer {
    std::string name;          // UTF-8
    bool drawable = false;     // LRHD がある（Camera Layer は LRCA）
    bool hidden = false;
    int opacity = 255;         // 0〜255
    int first = 0, last = 0;   // 絵のあるコマ
    int pre = 0, post = 0;     // 前後のふるまい（0 なし・1 繰り返し・2 往復・3 止める）
    std::vector<Image> images; // first から 1 コマ 1 枚
    std::vector<int> canon;    // コマの絵が実際に入っている images の番号（「前と同じ」をたどった先）
};

struct Camera {
    bool ok = false;
    double x = 0, y = 0, zoom = 1, w = 1920, h = 1080;   // 紙の上の中心と、枠 = w×zoom・h×zoom
};

struct CameraKey {
    double instant = 0;
    Camera cam;
};

struct Clip {
    std::u16string name;
    bool hidden = false;
    int frames = 0;                  // 絵のある最後のコマ + 1
    double fps = 0;                  // 0 なら作品のフレームレート
    std::vector<Layer> layers;       // 上から順
    std::vector<CameraKey> keys;     // instant の順
    Camera cam;                      // 1 コマ目のカメラ
};

struct Project {
    int width = 0, height = 0;
    double fps = 24;
    std::vector<Clip> clips;
};

bool parse(Source& src, Project& out, std::string* err);

// コマ frame に見える絵の番号（images の添字、前後のふるまいを含む）。無ければ -1
int image_at(const Layer& l, int frame);

// コマ frame のカメラ。キーの間は一定の速さで進む（TVPaint の tv_CameraInfoFrame と同じ）
Camera camera_at(const Clip& c, double frame);

// 紙の上の枠（左上と大きさ）
struct Rect {
    double x = 0, y = 0, w = 1, h = 1;
};
Rect frame_rect(const Project& p, const Camera& cam);

// 1 枚の絵の、紙の上の枠 r を w×h に縮めた premultiplied BGRA（8 ビット）。何も無ければ empty = true
bool decode_scaled(Source& src, const Project& p, const Image& img, const Rect& r, int w, int h, std::vector<uint8_t>& out, bool* empty,
                   std::string* err);

// コマ frame を TVPaint で見えるとおりに（表示のレイヤー・不透明度・白の紙）重ね、カメラの枠を w×h に縮める。
// out は BGRA（不透明）、stride バイトごとの行
bool render_frame(Source& src, const Project& p, const Clip& c, int frame, uint8_t* out, int w, int h, int stride, std::string* err);
inline bool render_clip(Source& src, const Project& p, const Clip& c, uint8_t* out, int w, int h, int stride, std::string* err) {
    return render_frame(src, p, c, 0, out, w, h, stride, err);
}

struct Cell { int x, y, w, h, clip; };
struct Layout { int width = 0, height = 0, gap = 0; std::vector<Cell> cells; };

// n 枚を maxw×maxh に並べる（枠の縦横比 aspect = 幅 / 高さ）。いちばん大きく並ぶ列の数を選ぶ
Layout layout(int n, double aspect, int maxw, int maxh);

std::string utf8(const std::u16string& s);

}  // namespace tvpp
