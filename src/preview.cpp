// エクスプローラーのプレビューウィンドウ（preview.h）
//   - カットをファイルの順に続けて再生し、最後まで行くと頭に戻る
//   - 絵の左上にカット名、下にカットごとに区切ったバー（クリック・ドラッグで移動）
//   - 絵をクリック・スペースで一時停止と再生、← → とホイールで 1 コマずつ、Home で頭へ
#include "preview.h"

#include <algorithm>
#include <cmath>
#include <new>

#include "iids.h"
#include "winsrc.h"

static const wchar_t* WND_CLASS = L"TvppThumbPreview";
static const int MARGIN = 8;    // 窓のふち
static const int BAR_H = 4;     // バーの太さ
static const int BAR_GAP = 6;   // 絵とバーの間
static const int SEG_GAP = 2;   // カットの区切り
static const UINT_PTR TIMER_TICK = 1, TIMER_SIZE = 2;
static const GUID BHID_Stream_ = {0x1cebb3ab, 0x7c10, 0x499a, {0xa4, 0x17, 0x92, 0xca, 0x16, 0xc4, 0xcb, 0x83}};
static const IID IID_Stream_ = {0x0000000c, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

void preview_attach(HINSTANCE inst) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = PreviewHandler::WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = WND_CLASS;
    RegisterClassW(&wc);
}

void preview_detach(HINSTANCE inst) { UnregisterClassW(WND_CLASS, inst); }

// prevhost.exe（エクスプローラーのプレビューウィンドウ）では IInitializeWithStream を出さない。
// prevhost.exe に渡されるストリームを窓のスレッドで読むと、読んでいるあいだに Unload などの呼び出しが割り込み、
// 止まることがあった（GGear で確認）。ストリームが無ければ、シェルはファイルの場所（IInitializeWithItem・IInitializeWithFile）で
// 初期化するので、ファイルを直接読む
static bool in_prevhost() {
    static int v = -1;
    if (v < 0) {
        wchar_t exe[MAX_PATH] = L"";
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        const wchar_t* n = exe;
        for (const wchar_t* p = exe; *p; p++)
            if (*p == L'\\' || *p == L'/') n = p + 1;
        v = lstrcmpiW(n, L"prevhost.exe") == 0 ? 1 : 0;
    }
    return v == 1;
}

PreviewHandler::PreviewHandler() {
    InterlockedIncrement(&g_refs);
    QueryPerformanceFrequency(&freq_);
}

PreviewHandler::~PreviewHandler() {
    Unload();
    if (site_) site_->Release();
    InterlockedDecrement(&g_refs);
}

IFACEMETHODIMP PreviewHandler::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == IID_Tp_Unknown || riid == IID_Tp_PreviewHandler) *ppv = static_cast<IPreviewHandler*>(this);
    else if (riid == IID_Tp_PreviewHandlerVisuals) *ppv = static_cast<IPreviewHandlerVisuals*>(this);
    else if (riid == IID_Tp_InitializeWithStream && !in_prevhost()) *ppv = static_cast<IInitializeWithStream*>(this);
    else if (riid == IID_Tp_InitializeWithFile) *ppv = static_cast<IInitializeWithFile*>(this);
    else if (riid == IID_Tp_InitializeWithItem) *ppv = static_cast<IInitializeWithItem*>(this);
    else if (riid == IID_Tp_ObjectWithSite) *ppv = static_cast<IObjectWithSite*>(this);
    else if (riid == IID_Tp_OleWindow) *ppv = static_cast<IOleWindow*>(this);
    else return E_NOINTERFACE;
    AddRef();
    return S_OK;
}

IFACEMETHODIMP_(ULONG) PreviewHandler::AddRef() { return InterlockedIncrement(&ref_); }

IFACEMETHODIMP_(ULONG) PreviewHandler::Release() {
    LONG r = InterlockedDecrement(&ref_);
    if (!r) delete this;
    return r;
}

IFACEMETHODIMP PreviewHandler::Initialize(IStream* s, DWORD) {
    if (stream_ || !path_.empty()) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
    if (!s) return E_INVALIDARG;
    stream_ = s;
    stream_->AddRef();
    diag_ |= DIAG_INIT_STREAM;
    return S_OK;
}

// ファイルの場所で受け取ったときはパスだけ保持し、ハンドルは開きっぱなしにしない
IFACEMETHODIMP PreviewHandler::Initialize(LPCWSTR path, DWORD) {
    if (stream_ || !path_.empty()) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
    if (!path || !*path) return E_INVALIDARG;
    DWORD attr = GetFileAttributesW(path);
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    path_ = path;
    diag_ |= DIAG_INIT_FILE;
    return S_OK;
}

IFACEMETHODIMP PreviewHandler::Initialize(IShellItem* item, DWORD mode) {
    if (stream_ || !path_.empty()) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
    if (!item) return E_INVALIDARG;
    PWSTR p = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
        HRESULT hr = Initialize((LPCWSTR)p, mode);
        CoTaskMemFree(p);
        if (SUCCEEDED(hr)) {
            diag_ = (diag_ & ~DIAG_INIT_FILE) | DIAG_INIT_ITEM;
            return hr;
        }
    }
    // ファイルの場所が無い（zip の中など）ときはストリームで
    IStream* s = nullptr;
    HRESULT hr = item->BindToHandler(nullptr, BHID_Stream_, IID_Stream_, (void**)&s);
    if (FAILED(hr)) return hr;
    stream_ = s;
    diag_ |= DIAG_INIT_ITEM;
    return S_OK;
}

IFACEMETHODIMP PreviewHandler::SetSite(IUnknown* site) {
    if (site_) site_->Release();
    site_ = site;
    if (site_) site_->AddRef();
    return S_OK;
}

IFACEMETHODIMP PreviewHandler::GetSite(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    return site_ ? site_->QueryInterface(riid, ppv) : E_FAIL;
}

IFACEMETHODIMP PreviewHandler::GetWindow(HWND* phwnd) {
    if (!phwnd) return E_INVALIDARG;
    *phwnd = parent_;
    return S_OK;
}

IFACEMETHODIMP PreviewHandler::SetBackgroundColor(COLORREF c) {
    bg_ = c;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    return S_OK;
}

IFACEMETHODIMP PreviewHandler::SetWindow(HWND hwnd, const RECT* prc) {
    if (!hwnd || !prc) return E_INVALIDARG;
    parent_ = hwnd;
    rc_ = *prc;
    if (hwnd_) {
        SetParent(hwnd_, parent_);
        Resize();
    }
    return S_OK;
}

IFACEMETHODIMP PreviewHandler::SetRect(const RECT* prc) {
    if (!prc) return E_INVALIDARG;
    rc_ = *prc;
    if (hwnd_) Resize();
    return S_OK;
}

IFACEMETHODIMP PreviewHandler::DoPreview() {
    if ((!stream_ && path_.empty()) || !parent_) return E_FAIL;
    if (!hwnd_) {
        hwnd_ = CreateWindowExW(0, WND_CLASS, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, rc_.left, rc_.top, rc_.right - rc_.left,
                                rc_.bottom - rc_.top, parent_, nullptr, g_inst, this);
        if (!hwnd_) return HRESULT_FROM_WIN32(GetLastError());
    }
    if (!player_ && !sheet_) {
        bool ok = false;
        try {
            ok = StartPlayer();
        } catch (...) {
            player_.reset();
        }
        if (!ok) {
            player_.reset();
            int w = std::min(2048, (int)(rc_.right - rc_.left) - 2 * MARGIN), h = std::min(2048, (int)(rc_.bottom - rc_.top) - 2 * MARGIN);
            if (w >= 16 && h >= 16) {
                try {
                    sheet_ = !path_.empty() ? render_sheet_file(path_.c_str(), w, h, &sw_, &sh_)
                                            : (stream_ ? render_sheet(stream_, w, h, &sw_, &sh_) : nullptr);
                } catch (...) {
                    sheet_ = nullptr;
                }
            }
        }
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
    return S_OK;
}

IFACEMETHODIMP PreviewHandler::Unload() {
    if (pump_) pump_->close();   // 窓を閉じると頼まれた読みができなくなるので、先に待っている読みを失敗させる
    if (hwnd_) {
        KillTimer(hwnd_, TIMER_TICK);
        KillTimer(hwnd_, TIMER_SIZE);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    frame_.reset();
    player_.reset();   // スレッドを止めてから
    pump_ = nullptr;
    path_.clear();
    diag_ = 0;
    if (sheet_) {
        DeleteObject(sheet_);
        sheet_ = nullptr;
    }
    if (stream_) {
        stream_->Release();
        stream_ = nullptr;
    }
    return S_OK;
}

IFACEMETHODIMP PreviewHandler::SetFocus() {
    if (!hwnd_) return S_FALSE;
    ::SetFocus(hwnd_);
    return S_OK;
}

IFACEMETHODIMP PreviewHandler::QueryFocus(HWND* phwnd) {
    if (!phwnd) return E_INVALIDARG;
    *phwnd = ::GetFocus();
    return S_OK;
}

IFACEMETHODIMP PreviewHandler::TranslateAccelerator(MSG* pmsg) {
    IPreviewHandlerFrame* frame = nullptr;
    HRESULT hr = S_FALSE;
    if (site_ && SUCCEEDED(site_->QueryInterface(IID_Tp_PreviewHandlerFrame, (void**)&frame))) {
        hr = frame->TranslateAccelerator(pmsg);
        frame->Release();
    }
    return hr;
}

// ---------------------------------------------------------------- 再生
bool PreviewHandler::StartPlayer() {
    // 読み方を順に試す。どれもできなければ false（並べた絵を出す）
    auto make = [](std::unique_ptr<tvpp::Source> src) {
        std::unique_ptr<tvpp::Player> p(new tvpp::Player(std::move(src), false));
        std::string err;
        if (!p->open(&err)) p.reset();
        return p;
    };
    std::unique_ptr<tvpp::Player> p;
    // 1. ファイルの場所が分かれば自分で開く（スレッドから同時に読める）
    std::wstring path = path_;
    bool check = false;
    uint64_t want = 0;
    if (path.empty() && stream_) {
        STATSTG st = {};
        if (SUCCEEDED(stream_->Stat(&st, STATFLAG_DEFAULT))) {
            diag_ |= DIAG_STAT;
            const wchar_t* n = st.pwcsName;   // ファイル名だけのこともある
            if (n && *n) diag_ |= DIAG_STAT_NAME;
            if (n && ((n[0] && n[1] == L':' && (n[2] == L'\\' || n[2] == L'/')) || (n[0] == L'\\' && n[1] == L'\\'))) {
                diag_ |= DIAG_STAT_FULL;
                path = n;
                check = true;
                want = st.cbSize.QuadPart;
            }
            if (st.pwcsName) CoTaskMemFree(st.pwcsName);
        }
    }
    if (!path.empty()) {
        std::unique_ptr<FileSource> fs(new FileSource());
        if (fs->open(path.c_str())) {
            diag_ |= DIAG_FILE_OPEN;
            if (!check || fs->size() == want) {
                diag_ |= DIAG_FILE_SIZE;
                p = make(std::move(fs));
                if (p) {
                    kind_ = 1;
                    if (stream_) { stream_->Release(); stream_ = nullptr; }   // 自分で開けた場合はシェルのストリームを解放する
                }
                else diag_ |= DIAG_FILE_PLAYER;
            }
        }
    }
    // 2. ほかのスレッドへ渡せる IStream（プロキシ・Free-Threaded）は読む専用のスレッドで
    if (!p && stream_) {
        int how = 0;
        bool ok = ComStreamSource::usable(stream_, &how);
        if (how & ComStreamSource::USE_PROXY) diag_ |= DIAG_PROXY;
        if (how & ComStreamSource::USE_FTM) diag_ |= DIAG_FTM;
        if (how & ComStreamSource::USE_MARSHAL) diag_ |= DIAG_MARSHAL;
        if (ok) {
            std::unique_ptr<ComStreamSource> cs(new ComStreamSource());
            if (cs->start(stream_)) {
                diag_ |= DIAG_READER;
                p = make(std::move(cs));
                if (p) kind_ = 2;
                else diag_ |= DIAG_READER_PLAYER;
            }
        }
    }
    // 3. それ以外は窓のスレッドで読む（ほかのスレッドは読みを頼んで待つ）
    PumpSource* pump = nullptr;
    if (!p && stream_) {
        std::unique_ptr<PumpSource> ps(new PumpSource(stream_, hwnd_, WM_TVPTHUMB_READ));
        if (ps->init()) {
            diag_ |= DIAG_PUMP;
            PumpSource* raw = ps.get();
            p = make(std::move(ps));
            if (p) {
                kind_ = 3;
                pump = raw;
                tvpp::Player* pl = p.get();
                p->set_service([raw] { raw->service(); });
                raw->on_request = [pl] { pl->kick(); };
            } else {
                diag_ |= DIAG_PUMP_PLAYER;
            }
        }
    }
    if (!p) return false;
    // プレビューウィンドウは軽めに持つ
    bool big = sizeof(void*) == 8;
    p->set_budget(big ? (size_t)384 << 20 : (size_t)96 << 20, big ? (size_t)128 << 20 : (size_t)48 << 20);
    player_ = std::move(p);
    pump_ = pump;
    Layout();
    SizePlayer();
    frame_ = player_->get(0, true);
    cur_ = 0;
    want_ = -1;
    Anchor();
    player_->play_from(0);
    Layout();
    SetTimer(hwnd_, TIMER_TICK, 10, nullptr);
    return true;
}

void PreviewHandler::Anchor() {
    QueryPerformanceCounter(&t0_);
    g0_ = cur_;
}

void PreviewHandler::SizePlayer() {
    if (!player_ || boxw_ < 16 || boxh_ < 16) return;
    player_->set_size(boxw_, boxh_);
    player_->play_from(cur_);
}

void PreviewHandler::Tick() {
    if (!player_) return;
    if (pump_) pump_->on_tick();
    int n = player_->count();
    if (want_ < 0 && playing_ && !seeking_) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        double el = (double)(now.QuadPart - t0_.QuadPart) / (double)freq_.QuadPart;
        long long t = g0_ + (long long)std::floor(el * player_->fps());
        if (t >= n) {   // 頭に戻る
            g0_ -= (int)(n * (t / n));
            t %= n;
        }
        if (t != cur_) {
            want_ = (int)t;
            waited_ = false;
        }
    }
    if (want_ < 0) return;
    auto f = player_->get(want_, false);
    if (!f) {
        waited_ = true;   // まだ描けていない。描けたらそこから続ける
        player_->play_from(want_);
        return;
    }
    frame_ = f;
    cur_ = want_;
    want_ = -1;
    if (waited_ || !playing_) Anchor();
    waited_ = false;
    player_->play_from(cur_);
    Layout();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void PreviewHandler::Show(int g) {
    if (!player_) return;
    int n = player_->count();
    want_ = ((g % n) + n) % n;
    waited_ = true;
    player_->play_from(want_);
    Tick();
}

// 一時停止して d コマ動かす（まだ出ていないコマを待っているときは、そのコマから数える）
void PreviewHandler::Step(int d) {
    SetPlaying(false);
    Show((want_ >= 0 ? want_ : cur_) + d);
}

void PreviewHandler::SetPlaying(bool on) {
    playing_ = on;
    if (on) Anchor();
}

void PreviewHandler::Seek(int x) {
    if (!player_ || bar_.right <= bar_.left) return;
    int n = player_->count();
    double u = (double)(x - bar_.left) / (bar_.right - bar_.left);
    int g = (int)std::floor(std::min(std::max(u, 0.0), 0.999999) * n);
    if (g != cur_) Show(g);
}

// ---------------------------------------------------------------- 窓
void PreviewHandler::Resize() {
    SetWindowPos(hwnd_, nullptr, rc_.left, rc_.top, rc_.right - rc_.left, rc_.bottom - rc_.top, SWP_NOZORDER | SWP_NOACTIVATE);
    int oldw = boxw_, oldh = boxh_;
    Layout();
    if (player_ && (std::abs(boxw_ - oldw) > 4 || std::abs(boxh_ - oldh) > 4)) SetTimer(hwnd_, TIMER_SIZE, 200, nullptr);   // 大きさが落ち着いてから描き直す
    if (sheet_ && stream_ && (std::abs(boxw_ - oldw) > 8 || std::abs(boxh_ - oldh) > 8)) {
        DeleteObject(sheet_);
        sheet_ = nullptr;
        try {
            sheet_ = render_sheet(stream_, std::min(2048, boxw_), std::min(2048, boxh_ + BAR_GAP + BAR_H), &sw_, &sh_);
        } catch (...) {
            sheet_ = nullptr;
        }
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void PreviewHandler::Layout() {
    int cw = rc_.right - rc_.left, ch = rc_.bottom - rc_.top;
    boxw_ = std::max(0, cw - 2 * MARGIN);
    boxh_ = std::max(0, ch - 2 * MARGIN - BAR_GAP - BAR_H);
    // 絵の大きさ: 描いた絵を枠に収める（大きさを変えている途中は前の絵を縮めて出す）
    double a = player_ ? player_->aspect() : 16.0 / 9.0;
    if (frame_ && frame_->h > 0) a = (double)frame_->w / frame_->h;
    int pw = boxw_, ph = (int)std::lround(boxw_ / a);
    if (ph > boxh_) {
        ph = boxh_;
        pw = (int)std::lround(boxh_ * a);
    }
    if (frame_ && frame_->w <= pw && frame_->h <= ph && (frame_->w >= pw - 2 || frame_->h >= ph - 2)) {
        pw = frame_->w;
        ph = frame_->h;
    }
    int total = ph + BAR_GAP + BAR_H;
    int x = (cw - pw) / 2, y = (ch - total) / 2;
    pic_ = {x, y, x + pw, y + ph};
    bar_ = {x, y + ph + BAR_GAP, x + pw, y + ph + BAR_GAP + BAR_H};
}

static COLORREF mix(COLORREF a, COLORREF b, double t) {
    return RGB((int)std::lround(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t), (int)std::lround(GetGValue(a) + (GetGValue(b) - GetGValue(a)) * t),
               (int)std::lround(GetBValue(a) + (GetBValue(b) - GetBValue(a)) * t));
}

static void fill(HDC dc, int l, int t, int r, int b, COLORREF c) {
    if (r <= l || b <= t) return;
    RECT rc = {l, t, r, b};
    SetBkColor(dc, c);
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &rc, nullptr, 0, nullptr);
}

void PreviewHandler::Paint(HDC dc) {
    RECT cr;
    GetClientRect(hwnd_, &cr);
    int cw = cr.right, ch = cr.bottom;
    if (cw <= 0 || ch <= 0) return;
    HDC mdc = CreateCompatibleDC(dc);
    HBITMAP mbmp = CreateCompatibleBitmap(dc, cw, ch);
    HGDIOBJ oldb = SelectObject(mdc, mbmp);
    fill(mdc, 0, 0, cw, ch, bg_);
    if (player_ && frame_) {
        // 絵
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = frame_->w;
        bi.bmiHeader.biHeight = -frame_->h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        int pw = pic_.right - pic_.left, ph = pic_.bottom - pic_.top;
        if (pw != frame_->w || ph != frame_->h) {
            SetStretchBltMode(mdc, HALFTONE);
            SetBrushOrgEx(mdc, 0, 0, nullptr);
        }
        StretchDIBits(mdc, pic_.left, pic_.top, pw, ph, 0, 0, frame_->w, frame_->h, frame_->px.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        // カット名（サムネイルと同じ白地に黒…ではなく黒地に白）
        int ci = player_->cut_of(cur_);
        if (ci >= 0 && pw >= 56 && ph >= 30) {
            const std::u16string& nm = player_->cuts()[ci].name;
            std::wstring name(nm.begin(), nm.end());
            int px = std::max(12, std::min(20, (int)std::lround(ph * 0.045)));
            LOGFONTW lf = {};
            lf.lfHeight = -px;
            lf.lfWeight = FW_SEMIBOLD;
            lf.lfCharSet = DEFAULT_CHARSET;
            lf.lfQuality = ANTIALIASED_QUALITY;
            wcscpy_s(lf.lfFaceName, L"Yu Gothic UI");
            HFONT font = CreateFontIndirectW(&lf);
            HGDIOBJ oldf = SelectObject(mdc, font);
            SIZE sz = {};
            GetTextExtentPoint32W(mdc, name.c_str(), (int)name.size(), &sz);
            int padx = std::max(3, px / 3), pady = std::max(1, px / 8);
            RECT r = {pic_.left, pic_.top, std::min(pic_.right, pic_.left + (int)sz.cx + 2 * padx), std::min(pic_.bottom, pic_.top + (int)sz.cy + 2 * pady)};
            ::SetTextColor(mdc, RGB(255, 255, 255));
            SetBkColor(mdc, RGB(0, 0, 0));
            ExtTextOutW(mdc, r.left + padx, r.top + pady, ETO_OPAQUE | ETO_CLIPPED, &r, name.c_str(), (UINT)name.size(), nullptr);
            SelectObject(mdc, oldf);
            DeleteObject(font);
        }
        // バー: カットごとに区切り、見せたところまで濃く
        int bw = bar_.right - bar_.left, n = player_->count();
        if (bw > 0 && n > 0) {
            double lum = 0.299 * GetRValue(bg_) + 0.587 * GetGValue(bg_) + 0.114 * GetBValue(bg_);
            COLORREF fg = lum > 128 ? RGB(0, 0, 0) : RGB(255, 255, 255);
            COLORREF track = mix(bg_, fg, 0.2);
            int at = bar_.left + (int)std::lround((double)(cur_ + 1) * bw / n);
            const auto& cuts = player_->cuts();
            for (size_t i = 0; i < cuts.size(); i++) {
                int l = bar_.left + (int)std::lround((double)cuts[i].start * bw / n);
                int r = bar_.left + (int)std::lround((double)(cuts[i].start + cuts[i].frames) * bw / n);
                if (i + 1 < cuts.size() && r - l > SEG_GAP * 2) r -= SEG_GAP;
                fill(mdc, l, bar_.top, std::min(r, at), bar_.bottom, fg);
                fill(mdc, std::max(l, at), bar_.top, r, bar_.bottom, track);
            }
        }
    } else if (sheet_) {
        int x = (cw - sw_) / 2, y = (ch - sh_) / 2;
        HDC sdc = CreateCompatibleDC(mdc);
        HGDIOBJ old = SelectObject(sdc, sheet_);
        BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        AlphaBlend(mdc, x, y, sw_, sh_, sdc, 0, 0, sw_, sh_, bf);
        SelectObject(sdc, old);
        DeleteDC(sdc);
    }
    BitBlt(dc, 0, 0, cw, ch, mdc, 0, 0, SRCCOPY);
    SelectObject(mdc, oldb);
    DeleteObject(mbmp);
    DeleteDC(mdc);
}

LRESULT PreviewHandler::Message(UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd_, &ps);
            Paint(dc);
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_TIMER:
            if (wp == TIMER_TICK) {
                Tick();
            } else if (wp == TIMER_SIZE) {
                KillTimer(hwnd_, TIMER_SIZE);
                SizePlayer();
                if (player_) Show(cur_);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            ::SetFocus(hwnd_);
            if (!player_) return 0;
            int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
            if (y >= bar_.top - BAR_GAP && y < bar_.bottom + MARGIN && x >= bar_.left - MARGIN && x < bar_.right + MARGIN) {
                seeking_ = true;
                SetCapture(hwnd_);
                Seek(x);
            } else if (x >= pic_.left && x < pic_.right && y >= pic_.top && y < pic_.bottom) {
                SetPlaying(!playing_);
            }
            return 0;
        }
        case WM_MOUSEMOVE:
            if (seeking_) Seek((short)LOWORD(lp));
            return 0;
        case WM_LBUTTONUP:
        case WM_CAPTURECHANGED:
            if (seeking_) {
                seeking_ = false;
                if (m == WM_LBUTTONUP) ReleaseCapture();
                Anchor();
            }
            return 0;
        case WM_KEYDOWN:
            if (!player_) break;
            if (wp == VK_SPACE) SetPlaying(!playing_);
            else if (wp == VK_LEFT || wp == VK_RIGHT) Step(wp == VK_LEFT ? -1 : 1);
            else if (wp == VK_HOME) Show(0);
            else break;
            return 0;
        case WM_MOUSEWHEEL: {
            if (!player_) break;
            wheel_ += GET_WHEEL_DELTA_WPARAM(wp);
            int steps = wheel_ / WHEEL_DELTA;
            if (steps) {
                wheel_ -= steps * WHEEL_DELTA;
                Step(-steps);   // 手前に回すと次のコマ
            }
            return 0;
        }
        case WM_TVPTHUMB_STATE:   // 動作確認用（test/wintest.cpp）
            return player_ ? (LRESULT)(cur_ | (playing_ ? 0x40000000 : 0) | (kind_ << 28)) : -1;
        case WM_TVPTHUMB_DIAG:
            return diag_;
        case WM_TVPTHUMB_READ:
            if (pump_) pump_->on_message();
            return 0;
        case WM_GETDLGCODE:
            return DLGC_WANTARROWS | DLGC_WANTCHARS;
    }
    return DefWindowProcW(hwnd_, m, wp, lp);
}

LRESULT CALLBACK PreviewHandler::WndProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    PreviewHandler* self = (PreviewHandler*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (m == WM_NCCREATE) {
        self = (PreviewHandler*)((CREATESTRUCTW*)lp)->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
        if (self) self->hwnd_ = h;
    }
    if (self && self->hwnd_ == h) return self->Message(m, wp, lp);
    return DefWindowProcW(h, m, wp, lp);
}
