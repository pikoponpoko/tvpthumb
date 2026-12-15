// 表示のクリップを続けて再生する（play.h）
#include "play.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace tvpp {

struct Player::LockedSource : Source {
    std::unique_ptr<Source> s;
    std::mutex m;
    explicit LockedSource(std::unique_ptr<Source> s_) : s(std::move(s_)) {}
    uint64_t size() override {
        std::lock_guard<std::mutex> g(m);
        return s->size();
    }
    bool read(uint64_t off, void* buf, size_t n) override {
        std::lock_guard<std::mutex> g(m);
        return s->read(off, buf, n);
    }
};

bool Player::LayerKey::operator<(const LayerKey& o) const {
    if (clip != o.clip) return clip < o.clip;
    if (layer != o.layer) return layer < o.layer;
    if (image != o.image) return image < o.image;
    if (size != o.size) return size < o.size;
    for (int i = 0; i < 4; i++)
        if (rect[i] != o.rect[i]) return rect[i] < o.rect[i];
    return false;
}

Player::Player(std::unique_ptr<Source> src, bool locked) {
    if (locked) {
        locked_.reset(new LockedSource(std::move(src)));
        src_ = locked_.get();
    } else {
        own_ = std::move(src);
        src_ = own_.get();
    }
    bool big = sizeof(void*) == 8;
    frame_budget_ = big ? (size_t)768 << 20 : (size_t)128 << 20;
    layer_budget_ = big ? (size_t)256 << 20 : (size_t)64 << 20;
}

Player::~Player() { stop(); }

static void quantize(const Rect& r, int64_t out[4]) {
    out[0] = (int64_t)std::llround(r.x * 64);
    out[1] = (int64_t)std::llround(r.y * 64);
    out[2] = (int64_t)std::llround(r.w * 64);
    out[3] = (int64_t)std::llround(r.h * 64);
}

bool Player::open(std::string* err) {
    if (!parse(*src_, proj_, err)) return false;
    fps_ = proj_.fps;
    std::map<std::vector<int64_t>, int> seen;
    for (size_t ci = 0; ci < proj_.clips.size(); ci++) {
        const Clip& c = proj_.clips[ci];
        if (c.hidden || c.frames <= 0) continue;
        if (cuts_.empty() && c.fps > 0) fps_ = c.fps;
        Cut cut;
        cut.clip = (int)ci;
        cut.start = (int)seq_.size();
        cut.frames = c.frames;
        cut.name = c.name;
        int cut_index = (int)cuts_.size();
        cuts_.push_back(cut);
        for (int f = 0; f < c.frames; f++) {
            // 同じ絵になるコマ = カメラの枠と、各レイヤーで見える絵が同じ
            std::vector<int64_t> key;
            key.push_back((int64_t)ci);
            int64_t q[4];
            quantize(frame_rect(proj_, camera_at(c, f)), q);
            key.insert(key.end(), q, q + 4);
            for (size_t li = 0; li < c.layers.size(); li++) {
                const Layer& l = c.layers[li];
                if (!l.drawable || l.hidden || l.opacity == 0) continue;
                int k = image_at(l, f);
                key.push_back(k < 0 ? -1 : l.canon[k]);
            }
            auto it = seen.find(key);
            int u;
            if (it == seen.end()) {
                u = (int)uniq_.size();
                seen.emplace(std::move(key), u);
                Unique un;
                un.clip = (int)ci;
                un.frame = f;
                un.cut = cut_index;
                uniq_.push_back(un);
            } else {
                u = it->second;
            }
            uniq_[u].uses.push_back((int)seq_.size());
            seq_.push_back(u);
            seqcut_.push_back(cut_index);
        }
    }
    if (seq_.empty()) {
        if (err) *err = "表示のクリップが無い";
        return false;
    }
    if (!(fps_ >= 1 && fps_ <= 240)) fps_ = 24;
    return true;
}

int Player::cut_of(int g) const {
    if (g < 0 || g >= (int)seqcut_.size()) return -1;
    return seqcut_[g];
}

double Player::aspect() const {
    if (cuts_.empty()) return 16.0 / 9.0;
    const Clip& c = proj_.clips[cuts_[0].clip];
    Rect r = frame_rect(proj_, camera_at(c, 0));
    return r.h > 0 ? r.w / r.h : 16.0 / 9.0;
}

// done() になるまで待つ。service_ があれば、待つあいだにほかのスレッドから頼まれた読みをする
template <class Pred>
void Player::wait_serving(std::unique_lock<std::mutex>& lk, Pred done) {
    while (!done()) {
        if (!service_) {
            done_cv_.wait(lk);
            continue;
        }
        uint64_t k = kicks_;
        lk.unlock();
        service_();
        lk.lock();
        if (done()) break;
        if (kicks_ != k) continue;   // 読みをしているあいだに頼まれた
        done_cv_.wait_for(lk, std::chrono::milliseconds(100));
    }
}

void Player::stop() {
    {
        std::unique_lock<std::mutex> lk(mu_);
        quit_ = true;
        cv_.notify_all();
        wait_serving(lk, [this] { return alive_ == 0; });
    }
    done_cv_.notify_all();
    for (auto& t : threads_) t.join();
    threads_.clear();
}

void Player::set_size(int w, int h) {
    w = std::max(16, w);
    h = std::max(16, h);
    stop();
    {
        std::lock_guard<std::mutex> g(mu_);
        if (w == boxw_ && h == boxh_ && !uniq_.empty() && cuts_[0].w) {
            quit_ = false;
        } else {
            boxw_ = w;
            boxh_ = h;
            gen_++;
            for (auto& u : uniq_) u.img.reset();
            frame_bytes_ = 0;
            for (auto& c : cuts_) {
                Rect r = frame_rect(proj_, camera_at(proj_.clips[c.clip], 0));
                double a = r.h > 0 ? r.w / r.h : 16.0 / 9.0;
                c.w = w;
                c.h = (int)std::lround(w / a);
                if (c.h > h) {
                    c.h = h;
                    c.w = std::max(1, (int)std::lround(h * a));
                }
                c.h = std::max(1, c.h);
            }
            std::lock_guard<std::mutex> lg(lmu_);
            layers_.clear();
            lru_.clear();
            layer_bytes_ = 0;
            quit_ = false;
        }
    }
    unsigned hw = std::thread::hardware_concurrency();
    int n = (int)std::max(1u, std::min(6u, hw > 1 ? hw - 1 : 1u));
    for (int i = 0; i < n; i++) threads_.emplace_back(&Player::worker, this);
}

void Player::play_from(int g) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (seq_.empty()) return;
        head_ = ((g % count()) + count()) % count();
    }
    cv_.notify_all();
}

int Player::distance_locked(const Unique& u) const {
    int n = count();
    auto it = std::lower_bound(u.uses.begin(), u.uses.end(), head_);
    if (it != u.uses.end()) return *it - head_;
    return u.uses.front() + n - head_;
}

bool Player::make_room_locked(size_t need, int dist) {
    if (frame_bytes_ + need <= frame_budget_) return true;
    // 次に見せるのがいちばん先の絵から捨てる（dist より先の物だけ）
    std::vector<std::pair<int, int>> far;   // (距離, 番号)
    for (size_t i = 0; i < uniq_.size(); i++) {
        if (!uniq_[i].img) continue;
        int d = distance_locked(uniq_[i]);
        if (d > dist) far.emplace_back(d, (int)i);
    }
    std::sort(far.begin(), far.end(), [](const std::pair<int, int>& a, const std::pair<int, int>& b) { return a.first > b.first; });
    size_t freeable = 0;
    for (auto& f : far) freeable += uniq_[f.second].img->px.size();
    if (frame_bytes_ + need > frame_budget_ + freeable) return false;
    for (auto& f : far) {
        if (frame_bytes_ + need <= frame_budget_) break;
        frame_bytes_ -= uniq_[f.second].img->px.size();
        uniq_[f.second].img.reset();
    }
    return frame_bytes_ + need <= frame_budget_;
}

int Player::pick_locked() {
    int n = count();
    for (int d = 0; d < n; d++) {
        int g = (head_ + d) % n;
        Unique& u = uniq_[seq_[g]];
        if (u.img || u.busy) continue;
        const Cut& c = cuts_[u.cut];
        size_t need = (size_t)c.w * c.h * 4;
        if (!make_room_locked(need, d)) return -1;
        return seq_[g];
    }
    return -1;
}

void Player::worker() {
    std::unique_lock<std::mutex> lk(mu_);
    alive_++;
    while (!quit_) {
        int u = pick_locked();
        if (u < 0) {
            cv_.wait(lk);
            continue;
        }
        uniq_[u].busy = true;
        uint64_t gen = gen_;
        lk.unlock();
        std::shared_ptr<const Frame> img;
        try {
            img = render(u);
        } catch (...) {
            img.reset();
        }
        lk.lock();
        uniq_[u].busy = false;
        if (gen == gen_ && img && !uniq_[u].img) {
            uniq_[u].img = img;
            frame_bytes_ += img->px.size();
        }
        done_cv_.notify_all();
    }
    alive_--;
    done_cv_.notify_all();
}

std::shared_ptr<const Frame> Player::get(int g, bool wait) {
    std::unique_lock<std::mutex> lk(mu_);
    if (g < 0 || g >= count()) return nullptr;
    int u = seq_[g];
    if (uniq_[u].img || !wait) return uniq_[u].img;
    wait_serving(lk, [&] { return !uniq_[u].busy || uniq_[u].img || quit_; });
    if (uniq_[u].img) return uniq_[u].img;
    // 自分で描く
    uniq_[u].busy = true;
    uint64_t gen = gen_;
    lk.unlock();
    std::shared_ptr<const Frame> img;
    try {
        img = render(u);
    } catch (...) {
        img.reset();
    }
    lk.lock();
    uniq_[u].busy = false;
    if (gen == gen_ && img && !uniq_[u].img && make_room_locked(img->px.size(), 0)) {
        uniq_[u].img = img;
        frame_bytes_ += img->px.size();
    }
    done_cv_.notify_all();
    return img;
}

std::shared_ptr<const std::vector<uint8_t>> Player::layer_image(int clip, int layer, int image, const Rect& rc, int w, int h) {
    LayerKey key;
    key.clip = clip;
    key.layer = layer;
    key.image = image;
    key.size = w << 16 | h;
    quantize(rc, key.rect);
    {
        std::lock_guard<std::mutex> g(lmu_);
        auto it = layers_.find(key);
        if (it != layers_.end()) {
            lru_.splice(lru_.end(), lru_, it->second.lru);
            return it->second.px;
        }
    }
    const Layer& l = proj_.clips[clip].layers[layer];
    std::vector<uint8_t> px;
    bool empty = true;
    std::shared_ptr<const std::vector<uint8_t>> res;
    if (decode_scaled(*src_, proj_, l.images[image], rc, w, h, px, &empty, nullptr) && !empty)
        res = std::make_shared<const std::vector<uint8_t>>(std::move(px));
    std::lock_guard<std::mutex> g(lmu_);
    if (layers_.count(key)) return res;
    LayerImg li;
    li.px = res;
    li.bytes = (res ? res->size() : 0) + 256;
    li.lru = lru_.insert(lru_.end(), key);
    layer_bytes_ += li.bytes;
    layers_.emplace(key, li);
    while (layer_bytes_ > layer_budget_ && lru_.size() > 1) {
        auto old = layers_.find(lru_.front());
        layer_bytes_ -= old->second.bytes;
        layers_.erase(old);
        lru_.pop_front();
    }
    return res;
}

std::shared_ptr<const Frame> Player::render(int ui) {
    const Unique& u = uniq_[ui];
    const Cut& cut = cuts_[u.cut];
    const Clip& c = proj_.clips[u.clip];
    int w = cut.w, h = cut.h;
    Rect rc = frame_rect(proj_, camera_at(c, u.frame));
    size_t nb = (size_t)w * h;
    std::vector<float> res(nb * 3, 255.0f);   // 白い紙
    for (size_t li = c.layers.size(); li-- > 0;) {   // 下から
        {
            std::lock_guard<std::mutex> g(mu_);
            if (quit_) return nullptr;
        }
        const Layer& l = c.layers[li];
        if (!l.drawable || l.hidden || l.opacity == 0) continue;
        int k = image_at(l, u.frame);
        if (k < 0) continue;
        auto img = layer_image(u.clip, (int)li, l.canon[k], rc, w, h);
        if (!img) continue;
        const uint8_t* a = img->data();
        float op = l.opacity / 255.0f;
        float* o = res.data();
        for (size_t i = 0; i < nb; i++, a += 4, o += 3) {
            if (!a[3]) continue;
            float sa = a[3] * op / 255.0f;
            o[0] = a[0] * op + o[0] * (1 - sa);
            o[1] = a[1] * op + o[1] * (1 - sa);
            o[2] = a[2] * op + o[2] * (1 - sa);
        }
    }
    auto f = std::make_shared<Frame>();
    f->w = w;
    f->h = h;
    f->px.resize(nb * 4);
    uint8_t* p = f->px.data();
    const float* o = res.data();
    for (size_t i = 0; i < nb; i++, p += 4, o += 3) {
        p[0] = (uint8_t)std::min(255.0f, o[0] + 0.5f);
        p[1] = (uint8_t)std::min(255.0f, o[1] + 0.5f);
        p[2] = (uint8_t)std::min(255.0f, o[2] + 0.5f);
        p[3] = 255;
    }
    return f;
}

}  // namespace tvpp
