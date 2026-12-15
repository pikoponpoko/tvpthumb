// 表示のクリップ（カット）をファイルの順に続けて再生する。先のコマを別のスレッドで描いて持っておく
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "tvpp.h"

namespace tvpp {

// 1 コマの絵（BGRA、不透明）
struct Frame {
    int w = 0, h = 0;
    std::vector<uint8_t> px;
};

struct Cut {
    int clip = 0;              // Project::clips の番号
    int start = 0, frames = 0; // 通しのコマ番号での頭と長さ
    int w = 0, h = 0;          // 描く大きさ（set_size の枠に収めた、カメラの枠の縦横比）
    std::u16string name;
};

class Player {
public:
    // src は読みごとに排他する（IStream のように同時に読めないもの）か、locked = false ならそのまま並べて読む
    Player(std::unique_ptr<Source> src, bool locked);
    ~Player();
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    bool open(std::string* err);
    int count() const { return (int)seq_.size(); }
    double fps() const { return fps_; }
    const std::vector<Cut>& cuts() const { return cuts_; }
    int cut_of(int g) const;
    double aspect() const;   // 最初のカットの枠の縦横比（幅 / 高さ）

    // 描いた絵を持っておく量の上限（バイト）。set_size の前に
    void set_budget(size_t frames, size_t layers) {
        frame_budget_ = frames;
        layer_budget_ = layers;
    }
    // 絵の大きさの上限。変えると描いた絵を捨てる。スレッドもここで始める
    void set_size(int w, int h);
    // 通しのコマ g の絵。まだ描けていなければ nullptr（wait なら描けるまで待つ）
    std::shared_ptr<const Frame> get(int g, bool wait);
    // 先読みの起点（いま見せているコマ）
    void play_from(int g);
    // スレッドを止める（デストラクタでも止まる）
    void stop();
    // 読みを窓のスレッドに頼む読み元のとき: get・stop を呼んだスレッドが、ほかのスレッドを待つあいだに f を呼ぶ（頼まれた読みをする）。
    // 読み元はほかのスレッドから頼まれたら kick() を呼ぶ。set_size の前に
    void set_service(std::function<void()> f) { service_ = std::move(f); }
    void kick() {
        {
            std::lock_guard<std::mutex> g(mu_);
            kicks_++;
        }
        done_cv_.notify_all();
    }

private:
    struct LockedSource;
    struct Unique {           // 同じ絵になるコマをまとめた 1 枚
        int clip = 0, frame = 0, cut = 0;
        std::vector<int> uses;   // この絵を見せる通しのコマ（昇順）
        std::shared_ptr<const Frame> img;
        bool busy = false;
    };
    struct LayerKey {
        int clip, layer, image, size;
        int64_t rect[4];
        bool operator<(const LayerKey& o) const;
    };
    struct LayerImg {
        std::shared_ptr<const std::vector<uint8_t>> px;   // 空の絵は nullptr
        size_t bytes = 0;
        std::list<LayerKey>::iterator lru;
    };

    void worker();
    template <class Pred> void wait_serving(std::unique_lock<std::mutex>& lk, Pred done);   // done() まで待つ（service_ を呼びながら）
    int pick_locked();                          // 次に描く Unique（無ければ -1）
    int distance_locked(const Unique& u) const; // 再生位置から次に見せるまでのコマ数
    bool make_room_locked(size_t need, int dist);
    std::shared_ptr<const Frame> render(int u_index);
    std::shared_ptr<const std::vector<uint8_t>> layer_image(int clip, int layer, int image, const Rect& rc, int w, int h);

    std::unique_ptr<Source> own_;
    std::unique_ptr<Source> locked_;
    Source* src_ = nullptr;
    Project proj_;
    double fps_ = 24;
    std::vector<Cut> cuts_;
    std::vector<int> seq_;      // 通しのコマ → Unique の番号
    std::vector<int> seqcut_;   // 通しのコマ → カット
    std::vector<Unique> uniq_;
    int boxw_ = 0, boxh_ = 0;

    std::mutex mu_;
    std::condition_variable cv_, done_cv_;
    std::vector<std::thread> threads_;
    bool quit_ = false;
    int alive_ = 0;             // 動いているスレッドの数
    uint64_t kicks_ = 0;        // kick() の回数
    std::function<void()> service_;
    int head_ = 0;
    size_t frame_bytes_ = 0, frame_budget_ = 0;
    uint64_t gen_ = 0;          // set_size のたびに増える（古い絵を捨てる）

    std::mutex lmu_;
    std::map<LayerKey, LayerImg> layers_;
    std::list<LayerKey> lru_;
    size_t layer_bytes_ = 0, layer_budget_ = 0;
};

}  // namespace tvpp
