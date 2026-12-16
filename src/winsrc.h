// Windows の読み元（tvpp::Source）: ファイル（同時に読める）、ほかのスレッドから来た IStream（読む専用のスレッドで 1 本ずつ読む）、
// 受け取ったスレッドでしか読めない IStream（窓のスレッドで読む）
#pragma once
#include <windows.h>
#include <objidl.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <cstring>
#include "tvpp.h"

// ファイルを保持し続けず読む（64 MB 以下はメモリへ一括読込、それ以上は都度開いて即閉じる）。
// ハンドルを開きっぱなしにしないため、プレビュー中でも TVPaint の上書き保存（リネーム置換）を妨げない。
struct FileSource : tvpp::Source {
    static constexpr uint64_t MEM_LIMIT = 64ull << 20;
    std::wstring path_;
    uint64_t sz_ = 0;
    FILETIME mtime_ = {};
    std::vector<uint8_t> mem_;
    bool in_mem_ = false;

    struct HandleGuard {
        HANDLE h = INVALID_HANDLE_VALUE;
        ~HandleGuard() {
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        }
    };

    bool open(const wchar_t* path) {
        path_.clear();
        sz_ = 0;
        mtime_ = {};
        mem_.clear();
        in_mem_ = false;
        if (!path || !*path) return false;

        HandleGuard g{CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
        if (g.h == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER li;
        if (!GetFileSizeEx(g.h, &li) || li.QuadPart < 0) return false;
        sz_ = (uint64_t)li.QuadPart;
        if (!GetFileTime(g.h, nullptr, nullptr, &mtime_)) mtime_ = {};

        if (sz_ <= MEM_LIMIT) {
            mem_.resize((size_t)sz_);
            size_t pos = 0;
            while (pos < mem_.size()) {
                DWORD want = (DWORD)std::min<size_t>(mem_.size() - pos, 1u << 26), got = 0;
                if (!ReadFile(g.h, mem_.data() + pos, want, &got, nullptr) || got == 0) {
                    mem_.clear();
                    return false;
                }
                pos += got;
            }
            in_mem_ = true;
            return true;
        }
        path_ = path;
        return true;
    }

    uint64_t size() override { return sz_; }

    bool read(uint64_t off, void* buf, size_t n) override {
        if (off > sz_ || n > sz_ - off) return false;
        if (n == 0) return true;
        if (in_mem_) {
            memcpy(buf, mem_.data() + off, n);
            return true;
        }
        HandleGuard g{CreateFileW(path_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr)};
        if (g.h == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER li;
        FILETIME ft = {};
        if (!GetFileSizeEx(g.h, &li) || (uint64_t)li.QuadPart != sz_) return false;
        if (GetFileTime(g.h, nullptr, nullptr, &ft) && (ft.dwLowDateTime != mtime_.dwLowDateTime || ft.dwHighDateTime != mtime_.dwHighDateTime))
            return false;

        uint8_t* p = (uint8_t*)buf;
        while (n) {
            OVERLAPPED ov = {};
            ov.Offset = (DWORD)off;
            ov.OffsetHigh = (DWORD)(off >> 32);
            DWORD want = (DWORD)std::min<size_t>(n, 1u << 30), got = 0;
            if (!ReadFile(g.h, p, want, &got, &ov) || got == 0) return false;
            p += got;
            off += got;
            n -= got;
        }
        return true;
    }
};

// エクスプローラーのプレビューに渡される IStream（別のプロセスのストリームのプロキシ）は、受け取ったスレッドでしか呼べない。
// そこで読む専用のスレッド（MTA）へマーシャルし直し、どのスレッドの読みもそのスレッドに頼んで待つ（読みは 1 本ずつ）。
// 受け取ったスレッドを通らないので、受け取ったスレッドが待っていても止まらない。
// 使えるのはプロキシか、どのスレッドからでも呼べる（Free-Threaded Marshaler の）ストリームだけ（usable で確かめる）
class ComStreamSource : public tvpp::Source {
public:
    // 受け取ったスレッドで呼ぶ。how に分かったこと（USE_*）を足す
    enum { USE_PROXY = 1, USE_FTM = 2, USE_MARSHAL = 4 };
    static bool usable(IStream* s, int* how = nullptr) {
        int dummy = 0;
        if (!how) how = &dummy;
        static const IID IID_ProxyManager = {0x00000008, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
        static const IID IID_ClientSecurity = {0x0000013d, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
        static const IID IID_Marshal = {0x00000003, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
        static const CLSID CLSID_FreeMarshaler = {0x0000033a, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
        IUnknown* p = nullptr;
        if (SUCCEEDED(s->QueryInterface(IID_ProxyManager, (void**)&p)) && p) {
            p->Release();
            *how |= USE_PROXY;
            return true;
        }
        if (SUCCEEDED(s->QueryInterface(IID_ClientSecurity, (void**)&p)) && p) {
            p->Release();
            *how |= USE_PROXY;
            return true;
        }
        IMarshal* m = nullptr;
        if (SUCCEEDED(s->QueryInterface(IID_Marshal, (void**)&m)) && m) {
            *how |= USE_MARSHAL;
            CLSID c = {};
            HRESULT hr = m->GetUnmarshalClass(IID_Stream(), s, MSHCTX_INPROC, nullptr, MSHLFLAGS_NORMAL, &c);
            m->Release();
            if (SUCCEEDED(hr) && IsEqualGUID(c, CLSID_FreeMarshaler)) {
                *how |= USE_FTM;
                return true;
            }
        }
        return false;
    }

    // 受け取ったスレッドで呼ぶ。読む専用のスレッドを立てる
    bool start(IStream* s) {
        STATSTG st = {};
        if (SUCCEEDED(s->Stat(&st, STATFLAG_NONAME))) {
            sz_ = st.cbSize.QuadPart;
        } else {
            LARGE_INTEGER z = {};
            ULARGE_INTEGER e = {};
            if (FAILED(s->Seek(z, STREAM_SEEK_END, &e))) return false;
            sz_ = e.QuadPart;
        }
        if (FAILED(CoMarshalInterThreadInterfaceInStream(IID_Stream(), s, &marshaled_))) {
            marshaled_ = nullptr;
            return false;
        }
        try {
            th_ = std::thread(&ComStreamSource::run, this);
        } catch (...) {
            CoReleaseMarshalData(marshaled_);
            marshaled_->Release();
            marshaled_ = nullptr;
            return false;
        }
        std::unique_lock<std::mutex> lk(m_);
        done_cv_.wait(lk, [this] { return ready_; });
        return ok_;
    }

    ~ComStreamSource() {
        {
            std::lock_guard<std::mutex> g(m_);
            quit_ = true;
            for (Req* r : q_) r->done = true;   // 待っている読みは失敗で返す
            q_.clear();
        }
        cv_.notify_all();
        done_cv_.notify_all();
        if (th_.joinable()) th_.join();
    }

    uint64_t size() override { return sz_; }

    bool read(uint64_t off, void* buf, size_t n) override {
        Req r;
        r.off = off;
        r.buf = buf;
        r.n = n;
        std::unique_lock<std::mutex> lk(m_);
        if (!ok_ || quit_) return false;
        q_.push_back(&r);
        cv_.notify_all();
        done_cv_.wait(lk, [&r] { return r.done; });
        return r.ok;
    }

private:
    struct Req {
        uint64_t off = 0;
        void* buf = nullptr;
        size_t n = 0;
        bool done = false, ok = false;
    };

    static const IID& IID_Stream() {
        static const IID iid = {0x0000000c, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
        return iid;
    }

    static bool read_stream(IStream* s, uint64_t off, void* buf, size_t n) {
        LARGE_INTEGER li;
        li.QuadPart = (LONGLONG)off;
        if (FAILED(s->Seek(li, STREAM_SEEK_SET, nullptr))) return false;
        uint8_t* p = (uint8_t*)buf;
        while (n) {
            ULONG want = (ULONG)std::min<size_t>(n, 1u << 30), got = 0;
            HRESULT hr = s->Read(p, want, &got);
            if (FAILED(hr) || got == 0) return false;
            p += got;
            n -= got;
        }
        return true;
    }

    void run() {
        HRESULT hi = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IStream* s = nullptr;
        HRESULT hr = CoGetInterfaceAndReleaseStream(marshaled_, IID_Stream(), (void**)&s);   // marshaled_ はここで放される
        marshaled_ = nullptr;
        {
            std::lock_guard<std::mutex> g(m_);
            ok_ = SUCCEEDED(hr) && s;
            ready_ = true;
        }
        done_cv_.notify_all();
        for (;;) {
            Req* r = nullptr;
            {
                std::unique_lock<std::mutex> lk(m_);
                cv_.wait(lk, [this] { return quit_ || !q_.empty(); });
                if (quit_) break;
                r = q_.front();
                q_.pop_front();
            }
            bool ok = s && read_stream(s, r->off, r->buf, r->n);
            {
                std::lock_guard<std::mutex> g(m_);
                r->ok = ok;
                r->done = true;
            }
            done_cv_.notify_all();
        }
        if (s) s->Release();
        if (SUCCEEDED(hi)) CoUninitialize();
    }

    IStream* marshaled_ = nullptr;
    uint64_t sz_ = 0;
    std::thread th_;
    std::mutex m_;
    std::condition_variable cv_, done_cv_;
    std::deque<Req*> q_;
    bool ready_ = false, ok_ = false, quit_ = false;
};

// 受け取ったスレッドでしか呼べず、ほかのスレッドへも渡せない IStream（プロキシでも Free-Threaded でもないもの）。
// 読みは受け取ったスレッド（窓のスレッド）がする: ほかのスレッドは頼みを積んで窓に msg を送り、終わるまで待つ。
// 受け取ったスレッドからの読みはその場でする。受け取ったスレッドがほかのスレッドを待つときは service() を呼ぶ（Player::set_service）
class PumpSource : public tvpp::Source {
public:
    PumpSource(IStream* s, HWND wnd, UINT msg) : s_(s), wnd_(wnd), msg_(msg), owner_(GetCurrentThreadId()) { s_->AddRef(); }
    ~PumpSource() {
        close();
        s_->Release();
    }

    bool init() {
        STATSTG st = {};
        if (SUCCEEDED(s_->Stat(&st, STATFLAG_NONAME))) {
            sz_ = st.cbSize.QuadPart;
            return true;
        }
        LARGE_INTEGER z = {};
        ULARGE_INTEGER e = {};
        if (FAILED(s_->Seek(z, STREAM_SEEK_END, &e))) return false;
        sz_ = e.QuadPart;
        return true;
    }

    // ほかのスレッドから頼まれたときに呼ぶ（Player::kick）
    std::function<void()> on_request;

    uint64_t size() override { return sz_; }

    bool read(uint64_t off, void* buf, size_t n) override {
        if (GetCurrentThreadId() == owner_) return read_stream(s_, off, buf, n);
        Req r;
        r.off = off;
        r.buf = buf;
        r.n = n;
        {
            std::lock_guard<std::mutex> g(m_);
            if (closed_) return false;
            q_.push_back(&r);
            if (!posted_) posted_ = PostMessageW(wnd_, msg_, 0, 0) != FALSE;
        }
        if (on_request) on_request();
        std::unique_lock<std::mutex> lk(m_);
        cv_.wait(lk, [&r] { return r.done; });
        return r.ok;
    }

    // 以下は受け取ったスレッド（窓のスレッド）で呼ぶ
    // 窓のメッセージ（msg）から: 前の tick からの持ち時間を使い切ったら、残りは次の tick に回す
    // （送ったメッセージは WM_PAINT・WM_TIMER より先に処理されるので、読み続けると描けなくなる）
    void on_message() { run(false); }
    // タイマー（約 10 ms ごと）から: 持ち時間を戻して読む
    void on_tick() {
        {
            std::lock_guard<std::mutex> g(m_);
            slice_ = std::chrono::steady_clock::now();
        }
        run(false);
    }
    // 窓のスレッドが再生の中で待っているとき（Player::wait_serving）: 全部読む
    void service() { run(true); }

    // 待っている読みとこれからの読みを失敗させる（窓を閉じる前に）
    void close() {
        {
            std::lock_guard<std::mutex> g(m_);
            closed_ = true;
            for (Req* r : q_) r->done = true;
            q_.clear();
        }
        cv_.notify_all();
    }

private:
    struct Req {
        uint64_t off = 0;
        void* buf = nullptr;
        size_t n = 0;
        bool done = false, ok = false;
    };

    void run(bool all) {
        if (running_) return;   // 読んでいるあいだに割り込まれたとき（同じストリームを入れ子で読まない）
        running_ = true;
        struct Done {
            bool& f;
            ~Done() { f = false; }
        } done{running_};
        for (;;) {
            Req* r = nullptr;
            {
                std::lock_guard<std::mutex> g(m_);
                if (q_.empty()) {
                    posted_ = false;
                    return;
                }
                if (!all && std::chrono::steady_clock::now() - slice_ > std::chrono::milliseconds(SLICE_MS)) {
                    posted_ = true;   // 次の on_tick まで送らない
                    return;
                }
                posted_ = false;
                r = q_.front();
                q_.pop_front();
            }
            bool ok = read_stream(s_, r->off, r->buf, r->n);
            {
                std::lock_guard<std::mutex> g(m_);
                r->ok = ok;
                r->done = true;
            }
            cv_.notify_all();
        }
    }

    static bool read_stream(IStream* s, uint64_t off, void* buf, size_t n) {
        LARGE_INTEGER li;
        li.QuadPart = (LONGLONG)off;
        if (FAILED(s->Seek(li, STREAM_SEEK_SET, nullptr))) return false;
        uint8_t* p = (uint8_t*)buf;
        while (n) {
            ULONG want = (ULONG)std::min<size_t>(n, 1u << 30), got = 0;
            HRESULT hr = s->Read(p, want, &got);
            if (FAILED(hr) || got == 0) return false;
            p += got;
            n -= got;
        }
        return true;
    }

    IStream* s_;
    HWND wnd_;
    UINT msg_;
    DWORD owner_;
    uint64_t sz_ = 0;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<Req*> q_;
    bool posted_ = false, closed_ = false;
    bool running_ = false;   // run() の中（受け取ったスレッドだけが触る）
    static const int SLICE_MS = 8;   // tick（約 10〜16 ms）ごとに窓のスレッドが読みに使ってよい時間
    std::chrono::steady_clock::time_point slice_ = std::chrono::steady_clock::now();
};
