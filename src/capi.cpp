// 再生を DLL の外（QuickLook のプラグイン）から使うための C の関数。tvpthumb.def で書き出す
//   h = TvpOpen(path) → TvpSetSize(h, 幅, 高さ) → TvpCut・TvpFrame … → TvpClose(h)
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>

#include "play.h"
#include "winsrc.h"

namespace {
struct Handle {
    std::unique_ptr<tvpp::Player> player;
};
tvpp::Player* P(void* h) { return h ? ((Handle*)h)->player.get() : nullptr; }
}  // namespace

extern "C" {

// .tvpp を開く（並べ方を読むだけで、絵はまだ描かない）。開けなければ nullptr
void* __stdcall TvpOpen(const wchar_t* path) {
    try {
        std::unique_ptr<FileSource> src(new FileSource());
        if (!path || !src->open(path)) return nullptr;
        std::unique_ptr<Handle> h(new Handle());
        h->player.reset(new tvpp::Player(std::move(src), false));
        std::string err;
        if (!h->player->open(&err)) return nullptr;
        return h.release();
    } catch (...) {
        return nullptr;
    }
}

void __stdcall TvpClose(void* h) {
    try {
        delete (Handle*)h;
    } catch (...) {
    }
}

int __stdcall TvpCount(void* h) { return P(h) ? P(h)->count() : 0; }

double __stdcall TvpFps(void* h) { return P(h) ? P(h)->fps() : 24; }

double __stdcall TvpAspect(void* h) { return P(h) ? P(h)->aspect() : 16.0 / 9.0; }

int __stdcall TvpCutCount(void* h) { return P(h) ? (int)P(h)->cuts().size() : 0; }

int __stdcall TvpCutOf(void* h, int g) { return P(h) ? P(h)->cut_of(g) : -1; }

// カット i の頭のコマ・長さ・描く大きさ（TvpSetSize の後）・名前（cap 文字まで、0 で終わる）
int __stdcall TvpCut(void* h, int i, int* start, int* frames, int* w, int* hh, wchar_t* name, int cap) {
    tvpp::Player* p = P(h);
    if (!p || i < 0 || i >= (int)p->cuts().size()) return 0;
    const tvpp::Cut& c = p->cuts()[i];
    if (start) *start = c.start;
    if (frames) *frames = c.frames;
    if (w) *w = c.w;
    if (hh) *hh = c.h;
    if (name && cap > 0) {
        int n = std::min((int)c.name.size(), cap - 1);
        for (int k = 0; k < n; k++) name[k] = (wchar_t)c.name[k];
        name[n] = 0;
    }
    return 1;
}

// 描く大きさの上限（変えると描いた絵を捨てる）。先読みのスレッドもここで始まる
void __stdcall TvpSetSize(void* h, int w, int hh) {
    try {
        if (P(h)) P(h)->set_size(w, hh);
    } catch (...) {
    }
}

// 描いた絵を持っておく量（MB）。TvpSetSize の前に
void __stdcall TvpSetBudget(void* h, int frames_mb, int layers_mb) {
    if (P(h)) P(h)->set_budget((size_t)std::max(16, frames_mb) << 20, (size_t)std::max(8, layers_mb) << 20);
}

void __stdcall TvpPlayFrom(void* h, int g) {
    if (P(h)) P(h)->play_from(g);
}

// 通しのコマ g の絵を dst（BGRA、stride バイトごとの行、maxw×maxh まで）へ。絵の大きさを ow・oh に。
// 1 = 写した、0 = まだ描けていない、-1 = 失敗（dst が小さいときも）
int __stdcall TvpFrame(void* h, int g, int wait, void* dst, int stride, int maxw, int maxh, int* ow, int* oh) {
    try {
        tvpp::Player* p = P(h);
        if (!p || !dst) return -1;
        auto f = p->get(g, wait != 0);
        if (!f) return wait ? -1 : 0;
        if (ow) *ow = f->w;
        if (oh) *oh = f->h;
        if (f->w > maxw || f->h > maxh || stride < f->w * 4) return -1;
        for (int y = 0; y < f->h; y++) memcpy((uint8_t*)dst + (size_t)y * stride, &f->px[(size_t)y * f->w * 4], (size_t)f->w * 4);
        return 1;
    } catch (...) {
        return -1;
    }
}

}  // extern "C"
