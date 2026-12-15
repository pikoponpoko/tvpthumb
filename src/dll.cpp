// エクスプローラー・XYplorer 用の .tvpp のサムネイル（IThumbnailProvider）とプレビュー（IPreviewHandler）。
// 各クリップの 1 コマ目をカメラの枠で並べ、カット名を左上に出す。登録はユーザーごと（HKCU、管理者は要らない）
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <propsys.h>
#include <ocidl.h>
#include <olectl.h>

#include <algorithm>
#include <new>
#include <string>
#include <vector>

#include "iids.h"
#include "label.h"
#include "tvpp.h"

// {9C5606CB-DAF2-4D14-BD87-2A3E2889D9CD}
static const CLSID CLSID_TvppThumb = {0x9c5606cb, 0xdaf2, 0x4d14, {0xbd, 0x87, 0x2a, 0x3e, 0x28, 0x89, 0xd9, 0xcd}};
// {03FD1E89-03A8-4A83-BB1D-51369358DCDA}
static const CLSID CLSID_TvppPreview = {0x03fd1e89, 0x03a8, 0x4a83, {0xbb, 0x1d, 0x51, 0x36, 0x93, 0x58, 0xdc, 0xda}};

// {76923FD5-51FD-4EFF-807B-473EDB6D5936} 右クリックの「ラベル」
static const CLSID CLSID_TvppLabelMenu = {0x76923fd5, 0x51fd, 0x4eff, {0x80, 0x7b, 0x47, 0x3e, 0xdb, 0x6d, 0x59, 0x36}};

static const wchar_t* SZ_THUMB = L"{9C5606CB-DAF2-4D14-BD87-2A3E2889D9CD}";
static const wchar_t* SZ_PREVIEW = L"{03FD1E89-03A8-4A83-BB1D-51369358DCDA}";
static const wchar_t* SHELLEX_THUMB = L"{E357FCCD-A995-4576-B01F-234630154E96}";
static const wchar_t* SHELLEX_PREVIEW = L"{8895B1C6-B41F-4C1C-A562-0D564250836F}";
static const wchar_t* NAME_THUMB = L"TVPaint tvpp Thumbnail";
static const wchar_t* NAME_PREVIEW = L"TVPaint tvpp Preview";
static const wchar_t* SZ_LABELMENU = L"{76923FD5-51FD-4EFF-807B-473EDB6D5936}";
static const wchar_t* NAME_LABELMENU = L"TVPthumb Label";

static HINSTANCE g_inst = nullptr;
static LONG g_refs = 0;
void dll_addref() { InterlockedIncrement(&g_refs); }
void dll_release() { InterlockedDecrement(&g_refs); }
static const wchar_t* WND_CLASS = L"TvppThumbPreview";

// ---------------------------------------------------------------- IStream を読む
struct StreamSource : tvpp::Source {
    IStream* s;
    uint64_t sz = 0;
    explicit StreamSource(IStream* s_) : s(s_) {
        STATSTG st = {};
        if (SUCCEEDED(s->Stat(&st, STATFLAG_NONAME))) {
            sz = st.cbSize.QuadPart;
        } else {
            LARGE_INTEGER z = {};
            ULARGE_INTEGER e = {};
            if (SUCCEEDED(s->Seek(z, STREAM_SEEK_END, &e))) sz = e.QuadPart;
        }
    }
    uint64_t size() override { return sz; }
    bool read(uint64_t off, void* buf, size_t n) override {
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
};

// ---------------------------------------------------------------- 並べた絵を作る
static std::wstring wide(const std::u16string& s) { return std::wstring(s.begin(), s.end()); }

static void draw_labels(HBITMAP bmp, uint8_t* bits, int width, const tvpp::Layout& L, const std::vector<std::wstring>& names) {
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return;
    HGDIOBJ oldb = SelectObject(dc, bmp);
    SetBkMode(dc, OPAQUE);
    SetTextColor(dc, RGB(255, 255, 255));
    SetBkColor(dc, RGB(0, 0, 0));
    int lastpx = 0;
    HFONT font = nullptr;
    HGDIOBJ oldf = nullptr;
    for (auto& c : L.cells) {
        if (c.w < 56 || c.h < 30) continue;   // 特大アイコン（256）で 10〜20 クリップでも名前を出す
        const std::wstring& name = names[c.clip];
        if (name.empty()) continue;
        int px = std::max(11, std::min(28, (int)(c.h * 0.11 + 0.5)));
        if (px != lastpx) {
            if (font) { SelectObject(dc, oldf); DeleteObject(font); }
            LOGFONTW lf = {};
            lf.lfHeight = -px;
            lf.lfWeight = FW_SEMIBOLD;
            lf.lfCharSet = DEFAULT_CHARSET;
            lf.lfQuality = ANTIALIASED_QUALITY;
            wcscpy_s(lf.lfFaceName, L"Yu Gothic UI");
            font = CreateFontIndirectW(&lf);
            oldf = SelectObject(dc, font);
            lastpx = px;
        }
        SIZE sz = {};
        GetTextExtentPoint32W(dc, name.c_str(), (int)name.size(), &sz);
        int padx = std::max(3, px / 3), pady = std::max(1, px / 8);
        RECT r = {c.x, c.y, std::min(c.x + c.w, c.x + (int)sz.cx + 2 * padx), std::min(c.y + c.h, c.y + (int)sz.cy + 2 * pady)};
        ExtTextOutW(dc, r.left + padx, r.top + pady, ETO_OPAQUE | ETO_CLIPPED, &r, name.c_str(), (UINT)name.size(), nullptr);
        GdiFlush();
        for (int y = r.top; y < r.bottom; y++)   // GDI は不透明度を書かないので直す（字の下地は不透明）
            for (int x = r.left; x < r.right; x++) bits[((size_t)y * width + x) * 4 + 3] = 255;
    }
    if (font) { SelectObject(dc, oldf); DeleteObject(font); }
    SelectObject(dc, oldb);
    DeleteDC(dc);
}

// maxw×maxh に収まる 32 ビット（premultiplied、すき間は透明）の絵。読めないときは nullptr
static HBITMAP render_sheet(IStream* stream, int maxw, int maxh, int* ow, int* oh) {
    StreamSource src(stream);
    tvpp::Project p;
    std::string err;
    if (!tvpp::parse(src, p, &err)) return nullptr;
    std::vector<const tvpp::Clip*> vis;
    for (auto& c : p.clips)
        if (!c.hidden) vis.push_back(&c);
    if (vis.empty()) return nullptr;
    double aspect = vis[0]->cam.ok ? vis[0]->cam.w / vis[0]->cam.h : (double)p.width / p.height;
    tvpp::Layout L = tvpp::layout((int)vis.size(), aspect, maxw, maxh);
    if (L.width <= 0 || L.height <= 0) return nullptr;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = L.width;
    bi.bmiHeader.biHeight = -L.height;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) return nullptr;
    uint8_t* px = (uint8_t*)bits;
    memset(px, 0, (size_t)L.width * L.height * 4);
    std::vector<std::wstring> names;
    for (auto* c : vis) names.push_back(wide(c->name));
    for (auto& c : L.cells) {
        uint8_t* dst = px + ((size_t)c.y * L.width + c.x) * 4;
        if (!tvpp::render_clip(src, p, *vis[c.clip], dst, c.w, c.h, L.width * 4, &err)) {
            for (int y = 0; y < c.h; y++) memset(dst + (size_t)y * L.width * 4, 255, (size_t)c.w * 4);
        }
    }
    draw_labels(bmp, px, L.width, L, names);
    if (ow) *ow = L.width;
    if (oh) *oh = L.height;
    return bmp;
}

// ---------------------------------------------------------------- サムネイル
// ラベルをファイルの場所で引くので、ストリームではなくファイル（パス）で受け取る（CLSID に DisableProcessIsolation=1）
class ThumbProvider final : public IThumbnailProvider, public IInitializeWithItem, public IInitializeWithFile {
public:
    ThumbProvider() { InterlockedIncrement(&g_refs); }
    ~ThumbProvider() {
        if (stream_) stream_->Release();
        InterlockedDecrement(&g_refs);
    }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_Tp_Unknown || riid == IID_Tp_ThumbnailProvider) *ppv = static_cast<IThumbnailProvider*>(this);
        else if (riid == IID_Tp_InitializeWithItem) *ppv = static_cast<IInitializeWithItem*>(this);
        else if (riid == IID_Tp_InitializeWithFile) *ppv = static_cast<IInitializeWithFile*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&ref_); }
    IFACEMETHODIMP_(ULONG) Release() {
        LONG r = InterlockedDecrement(&ref_);
        if (!r) delete this;
        return r;
    }
    IFACEMETHODIMP Initialize(LPCWSTR path, DWORD) {
        if (stream_) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        if (!path || !*path) return E_INVALIDARG;
        HRESULT hr = SHCreateStreamOnFileEx(path, STGM_READ | STGM_SHARE_DENY_NONE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &stream_);
        if (FAILED(hr)) return hr;
        path_ = path;
        return S_OK;
    }
    IFACEMETHODIMP Initialize(IShellItem* item, DWORD mode) {
        if (!item) return E_INVALIDARG;
        PWSTR p = nullptr;
        HRESULT hr = item->GetDisplayName(SIGDN_FILESYSPATH, &p);
        if (FAILED(hr)) return hr;
        hr = Initialize((LPCWSTR)p, mode);
        CoTaskMemFree(p);
        return hr;
    }
    IFACEMETHODIMP GetThumbnail(UINT cx, HBITMAP* phbmp, WTS_ALPHATYPE* alpha) {
        if (!phbmp || !alpha) return E_POINTER;
        *phbmp = nullptr;
        *alpha = WTSAT_UNKNOWN;
        if (!stream_) return E_UNEXPECTED;
        try {
            int maxdim = std::max(16, std::min((int)cx, 1280));
            int id = label::get(path_), t = id ? label::frame_width(maxdim) : 0;   // 枠はカット名の札に重ねず外側に足す
            HBITMAP bmp = render_sheet(stream_, maxdim - 2 * t, maxdim - 2 * t, nullptr, nullptr);
            if (!bmp) return E_FAIL;
            if (id) bmp = label::add_frame(bmp, id, t);
            *phbmp = bmp;
            *alpha = WTSAT_ARGB;
            return S_OK;
        } catch (...) {
            return E_OUTOFMEMORY;
        }
    }

private:
    LONG ref_ = 1;
    IStream* stream_ = nullptr;
    std::wstring path_;
};

// ---------------------------------------------------------------- プレビュー（エクスプローラーのプレビューウィンドウ）
class PreviewHandler final : public IPreviewHandler, public IPreviewHandlerVisuals, public IInitializeWithStream, public IObjectWithSite, public IOleWindow {
public:
    PreviewHandler() { InterlockedIncrement(&g_refs); }
    ~PreviewHandler() {
        Unload();
        if (site_) site_->Release();
        InterlockedDecrement(&g_refs);
    }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_Tp_Unknown || riid == IID_Tp_PreviewHandler) *ppv = static_cast<IPreviewHandler*>(this);
        else if (riid == IID_Tp_PreviewHandlerVisuals) *ppv = static_cast<IPreviewHandlerVisuals*>(this);
        else if (riid == IID_Tp_InitializeWithStream) *ppv = static_cast<IInitializeWithStream*>(this);
        else if (riid == IID_Tp_ObjectWithSite) *ppv = static_cast<IObjectWithSite*>(this);
        else if (riid == IID_Tp_OleWindow) *ppv = static_cast<IOleWindow*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&ref_); }
    IFACEMETHODIMP_(ULONG) Release() {
        LONG r = InterlockedDecrement(&ref_);
        if (!r) delete this;
        return r;
    }
    // IInitializeWithStream
    IFACEMETHODIMP Initialize(IStream* s, DWORD) {
        if (stream_) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        if (!s) return E_INVALIDARG;
        stream_ = s;
        stream_->AddRef();
        return S_OK;
    }
    // IObjectWithSite
    IFACEMETHODIMP SetSite(IUnknown* site) {
        if (site_) site_->Release();
        site_ = site;
        if (site_) site_->AddRef();
        return S_OK;
    }
    IFACEMETHODIMP GetSite(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        return site_ ? site_->QueryInterface(riid, ppv) : E_FAIL;
    }
    // IOleWindow
    IFACEMETHODIMP GetWindow(HWND* phwnd) {
        if (!phwnd) return E_INVALIDARG;
        *phwnd = parent_;
        return S_OK;
    }
    IFACEMETHODIMP ContextSensitiveHelp(BOOL) { return E_NOTIMPL; }
    // IPreviewHandlerVisuals
    IFACEMETHODIMP SetBackgroundColor(COLORREF c) {
        bg_ = c;
        if (hwnd_) InvalidateRect(hwnd_, nullptr, TRUE);
        return S_OK;
    }
    IFACEMETHODIMP SetFont(const LOGFONTW*) { return S_OK; }
    IFACEMETHODIMP SetTextColor(COLORREF) { return S_OK; }
    // IPreviewHandler
    IFACEMETHODIMP SetWindow(HWND hwnd, const RECT* prc) {
        if (!hwnd || !prc) return E_INVALIDARG;
        parent_ = hwnd;
        rc_ = *prc;
        if (hwnd_) {
            SetParent(hwnd_, parent_);
            Resize();
        }
        return S_OK;
    }
    IFACEMETHODIMP SetRect(const RECT* prc) {
        if (!prc) return E_INVALIDARG;
        rc_ = *prc;
        if (hwnd_) Resize();
        return S_OK;
    }
    IFACEMETHODIMP DoPreview() {
        if (!stream_ || !parent_) return E_FAIL;
        if (!hwnd_) {
            hwnd_ = CreateWindowExW(0, WND_CLASS, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, rc_.left, rc_.top, rc_.right - rc_.left,
                                    rc_.bottom - rc_.top, parent_, nullptr, g_inst, this);
            if (!hwnd_) return HRESULT_FROM_WIN32(GetLastError());
        }
        Render();
        InvalidateRect(hwnd_, nullptr, TRUE);
        return S_OK;
    }
    IFACEMETHODIMP Unload() {
        if (hwnd_) {
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
        if (bmp_) {
            DeleteObject(bmp_);
            bmp_ = nullptr;
        }
        if (stream_) {
            stream_->Release();
            stream_ = nullptr;
        }
        return S_OK;
    }
    IFACEMETHODIMP SetFocus() { return S_FALSE; }
    IFACEMETHODIMP QueryFocus(HWND* phwnd) {
        if (!phwnd) return E_INVALIDARG;
        *phwnd = ::GetFocus();
        return S_OK;
    }
    IFACEMETHODIMP TranslateAccelerator(MSG* pmsg) {
        IPreviewHandlerFrame* frame = nullptr;
        HRESULT hr = S_FALSE;
        if (site_ && SUCCEEDED(site_->QueryInterface(IID_Tp_PreviewHandlerFrame, (void**)&frame))) {
            hr = frame->TranslateAccelerator(pmsg);
            frame->Release();
        }
        return hr;
    }

    static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
        PreviewHandler* self = (PreviewHandler*)GetWindowLongPtrW(h, GWLP_USERDATA);
        if (m == WM_NCCREATE) {
            self = (PreviewHandler*)((CREATESTRUCTW*)lp)->lpCreateParams;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
        }
        if (self && m == WM_PAINT) {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            self->Paint(h, dc);
            EndPaint(h, &ps);
            return 0;
        }
        if (m == WM_ERASEBKGND) return 1;
        return DefWindowProcW(h, m, wp, lp);
    }

private:
    void Resize() {
        SetWindowPos(hwnd_, nullptr, rc_.left, rc_.top, rc_.right - rc_.left, rc_.bottom - rc_.top, SWP_NOZORDER | SWP_NOACTIVATE);
        int w = rc_.right - rc_.left, h = rc_.bottom - rc_.top;
        if (stream_ && (std::abs(w - rw_) > 8 || std::abs(h - rh_) > 8)) Render();   // 大きさが変わったら並べ直す
        InvalidateRect(hwnd_, nullptr, TRUE);
    }
    void Render() {
        if (bmp_) {
            DeleteObject(bmp_);
            bmp_ = nullptr;
        }
        int w = std::min(2048, (int)(rc_.right - rc_.left) - 2 * MARGIN), h = std::min(2048, (int)(rc_.bottom - rc_.top) - 2 * MARGIN);
        bw_ = bh_ = 0;
        if (w < 16 || h < 16) return;
        try {
            bmp_ = render_sheet(stream_, w, h, &bw_, &bh_);
        } catch (...) {
            bmp_ = nullptr;
        }
        rw_ = rc_.right - rc_.left;
        rh_ = rc_.bottom - rc_.top;
    }
    void Paint(HWND h, HDC dc) {
        RECT r;
        GetClientRect(h, &r);
        HBRUSH br = CreateSolidBrush(bg_);
        FillRect(dc, &r, br);
        DeleteObject(br);
        if (!bmp_) return;
        int x = r.left + (r.right - r.left - bw_) / 2, y = r.top + (r.bottom - r.top - bh_) / 2;
        HDC mdc = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(mdc, bmp_);
        BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        AlphaBlend(dc, x, y, bw_, bh_, mdc, 0, 0, bw_, bh_, bf);
        SelectObject(mdc, old);
        DeleteDC(mdc);
    }

    static constexpr int MARGIN = 8;
    LONG ref_ = 1;
    IStream* stream_ = nullptr;
    IUnknown* site_ = nullptr;
    HWND parent_ = nullptr, hwnd_ = nullptr;
    RECT rc_ = {};
    COLORREF bg_ = RGB(255, 255, 255);
    HBITMAP bmp_ = nullptr;
    int bw_ = 0, bh_ = 0, rw_ = 0, rh_ = 0;
};

// ---------------------------------------------------------------- クラスファクトリー
template <class T>
class Factory final : public IClassFactory {
public:
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_Tp_Unknown || riid == IID_Tp_ClassFactory) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&ref_); }
    IFACEMETHODIMP_(ULONG) Release() {
        LONG r = InterlockedDecrement(&ref_);
        if (!r) delete this;
        return r;
    }
    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        T* obj = new (std::nothrow) T();
        if (!obj) return E_OUTOFMEMORY;
        HRESULT hr = obj->QueryInterface(riid, ppv);
        obj->Release();
        return hr;
    }
    IFACEMETHODIMP LockServer(BOOL lock) {
        if (lock) InterlockedIncrement(&g_refs);
        else InterlockedDecrement(&g_refs);
        return S_OK;
    }
    Factory() { InterlockedIncrement(&g_refs); }
    ~Factory() { InterlockedDecrement(&g_refs); }

private:
    LONG ref_ = 1;
};

// 右クリックのメニューは label.cpp で作る
class LabelMenuFactory final : public IClassFactory {
public:
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_Tp_Unknown || riid == IID_Tp_ClassFactory) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&ref_); }
    IFACEMETHODIMP_(ULONG) Release() {
        LONG r = InterlockedDecrement(&ref_);
        if (!r) delete this;
        return r;
    }
    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) {
        if (outer) return CLASS_E_NOAGGREGATION;
        return label_menu_create(riid, ppv);
    }
    IFACEMETHODIMP LockServer(BOOL lock) {
        if (lock) InterlockedIncrement(&g_refs);
        else InterlockedDecrement(&g_refs);
        return S_OK;
    }
    LabelMenuFactory() { InterlockedIncrement(&g_refs); }
    ~LabelMenuFactory() { InterlockedDecrement(&g_refs); }

private:
    LONG ref_ = 1;
};

// ---------------------------------------------------------------- 登録（HKCU）
// .tvpp の拡張子のキー（XYplorer もここを見る）に ShellEx、拡張子と SystemFileAssociations に「影なし・アイコンを重ねない」。
// TVPaint の関連付け（既定のプログラム・開くコマンド）には触らない。外すときは足した物だけ消す
static bool set_str(HKEY root, const std::wstring& key, const wchar_t* name, const std::wstring& val) {
    HKEY k;
    if (RegCreateKeyExW(root, key.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS) return false;
    LONG r = RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)val.c_str(), (DWORD)((val.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

static bool set_dword(HKEY root, const std::wstring& key, const wchar_t* name, DWORD v) {
    HKEY k;
    if (RegCreateKeyExW(root, key.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS) return false;
    LONG r = RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

static void del_value(const std::wstring& key, const wchar_t* name) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    RegDeleteValueW(k, name);
    RegCloseKey(k);
}

// 値も下のキーもない空のキーだけ消す
static void del_if_empty(const std::wstring& key) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_READ, &k) != ERROR_SUCCESS) return;
    DWORD subkeys = 1, values = 1;
    LONG r = RegQueryInfoKeyW(k, nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr, &values, nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(k);
    if (r == ERROR_SUCCESS && subkeys == 0 && values == 0) RegDeleteKeyW(HKEY_CURRENT_USER, key.c_str());
}

// CLSID を消す（32 ビットの regsvr32 からは 32 ビット用の表、64 ビットからは 64 ビット用の表が消える）
static void del_clsid(const std::wstring& key) { RegDeleteTreeW(HKEY_CURRENT_USER, key.c_str()); }

static std::wstring module_path() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(g_inst, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    return std::wstring(buf, n);
}

static const wchar_t* KEY_CLSID = L"Software\\Classes\\CLSID\\";
static const wchar_t* KEY_EXT = L"Software\\Classes\\.tvpp";
static const wchar_t* KEY_SFA = L"Software\\Classes\\SystemFileAssociations\\.tvpp";
static const wchar_t* KEY_MENU = L"\\ShellEx\\ContextMenuHandlers\\TVPthumbLabel";
static const wchar_t* KEY_PREVIEWERS = L"Software\\Microsoft\\Windows\\CurrentVersion\\PreviewHandlers";

extern "C" HRESULT __stdcall DllRegisterServer() {
    std::wstring path = module_path();
    std::wstring clsid = KEY_CLSID, ext = KEY_EXT, sfa = KEY_SFA;
    bool ok = true;
    // サムネイル
    ok &= set_str(HKEY_CURRENT_USER, clsid + SZ_THUMB, nullptr, NAME_THUMB);
    ok &= set_str(HKEY_CURRENT_USER, clsid + SZ_THUMB + L"\\InprocServer32", nullptr, path);
    ok &= set_str(HKEY_CURRENT_USER, clsid + SZ_THUMB + L"\\InprocServer32", L"ThreadingModel", L"Apartment");
    ok &= set_dword(HKEY_CURRENT_USER, clsid + SZ_THUMB, L"DisableProcessIsolation", 1);
    ok &= set_str(HKEY_CURRENT_USER, ext + L"\\ShellEx\\" + SHELLEX_THUMB, nullptr, SZ_THUMB);
    // 影・ふち・アプリのアイコンを重ねない
    for (const std::wstring& k : {ext, sfa}) {
        ok &= set_dword(HKEY_CURRENT_USER, k, L"Treatment", 0);
        ok &= set_str(HKEY_CURRENT_USER, k, L"TypeOverlay", L"");
    }
    // プレビュー（64 ビットは prevhost の AppID、32 ビットは 64 ビットの Windows の上の 32 ビット用）
    const wchar_t* appid = sizeof(void*) == 8 ? L"{6d2b5079-2f0b-48dd-ab7f-97cec514d30b}" : L"{534A1E02-D58F-44f0-B58B-36CBED287C7C}";
    ok &= set_str(HKEY_CURRENT_USER, clsid + SZ_PREVIEW, nullptr, NAME_PREVIEW);
    ok &= set_str(HKEY_CURRENT_USER, clsid + SZ_PREVIEW, L"DisplayName", NAME_PREVIEW);
    ok &= set_str(HKEY_CURRENT_USER, clsid + SZ_PREVIEW, L"AppID", appid);
    ok &= set_str(HKEY_CURRENT_USER, clsid + SZ_PREVIEW + L"\\InprocServer32", nullptr, path);
    ok &= set_str(HKEY_CURRENT_USER, clsid + SZ_PREVIEW + L"\\InprocServer32", L"ThreadingModel", L"Apartment");
    ok &= set_str(HKEY_CURRENT_USER, ext + L"\\ShellEx\\" + SHELLEX_PREVIEW, nullptr, SZ_PREVIEW);
    ok &= set_str(HKEY_CURRENT_USER, KEY_PREVIEWERS, SZ_PREVIEW, NAME_PREVIEW);
    // 右クリックの「ラベル」（TVPaint の ProgID に関係なく出るよう SystemFileAssociations に）
    ok &= set_str(HKEY_CURRENT_USER, clsid + SZ_LABELMENU, nullptr, NAME_LABELMENU);
    ok &= set_str(HKEY_CURRENT_USER, clsid + SZ_LABELMENU + L"\\InprocServer32", nullptr, path);
    ok &= set_str(HKEY_CURRENT_USER, clsid + SZ_LABELMENU + L"\\InprocServer32", L"ThreadingModel", L"Apartment");
    ok &= set_str(HKEY_CURRENT_USER, sfa + KEY_MENU, nullptr, SZ_LABELMENU);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return ok ? S_OK : SELFREG_E_CLASS;
}

extern "C" HRESULT __stdcall DllUnregisterServer() {
    std::wstring clsid = KEY_CLSID, ext = KEY_EXT, sfa = KEY_SFA;
    del_clsid(clsid + SZ_THUMB);
    del_clsid(clsid + SZ_PREVIEW);
    del_clsid(clsid + SZ_LABELMENU);
    RegDeleteKeyW(HKEY_CURRENT_USER, (sfa + KEY_MENU).c_str());
    del_if_empty(sfa + L"\\ShellEx\\ContextMenuHandlers");
    del_if_empty(sfa + L"\\ShellEx");
    RegDeleteKeyW(HKEY_CURRENT_USER, (ext + L"\\ShellEx\\" + SHELLEX_THUMB).c_str());
    RegDeleteKeyW(HKEY_CURRENT_USER, (ext + L"\\ShellEx\\" + SHELLEX_PREVIEW).c_str());
    del_if_empty(ext + L"\\ShellEx");
    for (const std::wstring& k : {ext, sfa}) {
        del_value(k, L"Treatment");
        del_value(k, L"TypeOverlay");
        del_if_empty(k);
    }
    del_value(KEY_PREVIEWERS, SZ_PREVIEW);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return S_OK;
}

extern "C" HRESULT __stdcall DllGetClassObject(REFCLSID clsid, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    IClassFactory* f = nullptr;
    if (clsid == CLSID_TvppThumb) f = new (std::nothrow) Factory<ThumbProvider>();
    else if (clsid == CLSID_TvppPreview) f = new (std::nothrow) Factory<PreviewHandler>();
    else if (clsid == CLSID_TvppLabelMenu) f = new (std::nothrow) LabelMenuFactory();
    else return CLASS_E_CLASSNOTAVAILABLE;
    if (!f) return E_OUTOFMEMORY;
    HRESULT hr = f->QueryInterface(riid, ppv);
    f->Release();
    return hr;
}

extern "C" HRESULT __stdcall DllCanUnloadNow() { return g_refs == 0 ? S_OK : S_FALSE; }

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_inst = inst;
        DisableThreadLibraryCalls(inst);
        WNDCLASSW wc = {};
        wc.lpfnWndProc = PreviewHandler::WndProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.lpszClassName = WND_CLASS;
        RegisterClassW(&wc);
    } else if (reason == DLL_PROCESS_DETACH) {
        UnregisterClassW(WND_CLASS, inst);
    }
    return TRUE;
}
