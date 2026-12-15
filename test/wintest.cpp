// 動作確認用（Windows・Wine）。結果は PNG に書く
//   tvpthumb_test direct DLL FILE.tvpp OUT.png [大きさ]   DLL を直接読んでサムネイルを作る
//   tvpthumb_test shell FILE.tvpp OUT.png [大きさ]        登録済みのシェル（エクスプローラーと同じ道）でサムネイルを取る
//   tvpthumb_test preview DLL FILE.tvpp OUT.png [幅 高さ]  プレビューの窓を作って描かれた絵を撮る
//   tvpthumb_test play DLL FILE.tvpp OUT [幅 高さ] [file|proxy|local|path|item|auto|host]
//                                                    プレビューの窓で再生・一時停止・コマ送り・移動・大きさの変更を試す（途中の画面を OUT_n.png に）。
//                                                    file: SHCreateStreamOnFileEx のストリームを渡す（決めないときはこれ）
//                                                    proxy: ファイル名だけを返す IStream を別のスレッドから渡す（プロキシ）
//                                                    local: ファイル名だけを返す IStream を同じスレッドで渡す（窓のスレッドで読む形）
//                                                    path: IInitializeWithFile でパスを渡す / item: IInitializeWithItem でシェルの項目を渡す
//                                                    auto: シェルと同じく、使える初期化方法をストリーム → 項目 → パスの順に選ぶ
//                                                    host: 登録済みのプレビューを prevhost.exe で動かし、auto で渡す（エクスプローラーと同じ道。DLL は使わない）
//   tvpthumb_test probe [秒 [窓]]                     いま開いているプレビュー（エクスプローラーなど）を探し、出しているコマを秒の間をあけて 2 回読む（窓: その窓の中だけ、10 進の HWND）
//   tvpthumb_test capi DLL FILE.tvpp OUT.raw 幅 高さ        QuickLook 用の C の関数で全コマを描き、BGRA を続けて書く
//   tvpthumb_test cycle DLL FILE.tvpp [回数]                 プレビューを出してすぐ閉じるのを繰り返す（ファイルを次々に選ぶとき。file・proxy・local を順に）
//   tvpthumb_test refresh フォルダー [大きさ,…]            フォルダーの .tvpp のサムネイルを作り直してシェルのキャッシュに入れ直す（.tvpp には触らない）
//   tvpthumb_test menu DLL VERB FILE…                     右クリックの「ラベル」を呼ぶ（VERB は red … gray、none で外す、list でメニューの中身）
#include <windows.h>
#include <psapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <thumbcache.h>
#include <zlib.h>

#include "../src/iids.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

static const CLSID CLSID_TvppThumb = {0x9c5606cb, 0xdaf2, 0x4d14, {0xbd, 0x87, 0x2a, 0x3e, 0x28, 0x89, 0xd9, 0xcd}};
static const CLSID CLSID_TvppPreview = {0x03fd1e89, 0x03a8, 0x4a83, {0xbb, 0x1d, 0x51, 0x36, 0x93, 0x58, 0xdc, 0xda}};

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

// HBITMAP（32 ビット、premultiplied）を RGBA の PNG に
static bool save_png(HBITMAP bmp, const wchar_t* path, bool has_alpha) {
    BITMAP bm = {};
    if (!GetObjectW(bmp, sizeof(bm), &bm)) return false;
    int w = bm.bmWidth, h = bm.bmHeight;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    std::vector<uint8_t> px((size_t)w * h * 4);
    HDC dc = GetDC(nullptr);
    int got = GetDIBits(dc, bmp, 0, h, px.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (got != h) return false;
    std::vector<uint8_t> raw;
    for (int y = 0; y < h; y++) {
        raw.push_back(0);
        for (int x = 0; x < w; x++) {
            const uint8_t* p = &px[((size_t)y * w + x) * 4];
            uint8_t a = has_alpha ? p[3] : 255;
            auto un = [a](uint8_t c) { return a == 0 ? 0 : (uint8_t)std::min(255, (c * 255 + a / 2) / a); };
            raw.push_back(un(p[2])); raw.push_back(un(p[1])); raw.push_back(un(p[0])); raw.push_back(a);
        }
    }
    uLongf n = compressBound((uLong)raw.size());
    std::vector<uint8_t> z(n);
    if (compress2(z.data(), &n, raw.data(), (uLong)raw.size(), 6) != Z_OK) return false;
    z.resize(n);
    FILE* f = _wfopen(path, L"wb");
    if (!f) return false;
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    std::vector<uint8_t> ih;
    put32(ih, (uint32_t)w); put32(ih, (uint32_t)h);
    ih.push_back(8); ih.push_back(6); ih.push_back(0); ih.push_back(0); ih.push_back(0);
    chunk(f, "IHDR", ih);
    chunk(f, "IDAT", z);
    chunk(f, "IEND", {});
    fclose(f);
    printf("saved %dx%d\n", w, h);
    return true;
}

typedef HRESULT(__stdcall* GetClassObjectFn)(REFCLSID, REFIID, void**);

static HRESULT create_from_dll(const wchar_t* dll, REFCLSID clsid, REFIID iid, void** ppv) {
    HMODULE m = LoadLibraryW(dll);
    if (!m) { printf("LoadLibrary failed %lu\n", GetLastError()); return E_FAIL; }
    GetClassObjectFn fn = (GetClassObjectFn)GetProcAddress(m, "DllGetClassObject");
    if (!fn) { printf("no DllGetClassObject\n"); return E_FAIL; }
    IClassFactory* f = nullptr;
    HRESULT hr = fn(clsid, IID_Tp_ClassFactory, (void**)&f);
    if (FAILED(hr)) { printf("DllGetClassObject %08lx\n", hr); return hr; }
    hr = f->CreateInstance(nullptr, iid, ppv);
    f->Release();
    return hr;
}

static int direct(const wchar_t* dll, const wchar_t* file, const wchar_t* out, int size) {
    IThumbnailProvider* tp = nullptr;
    HRESULT hr = create_from_dll(dll, CLSID_TvppThumb, IID_Tp_ThumbnailProvider, (void**)&tp);
    if (FAILED(hr)) { printf("create %08lx\n", hr); return 1; }
    IInitializeWithFile* iwf = nullptr;
    hr = tp->QueryInterface(IID_Tp_InitializeWithFile, (void**)&iwf);
    if (FAILED(hr)) { printf("QI file %08lx\n", hr); return 1; }
    hr = iwf->Initialize(file, STGM_READ);
    if (FAILED(hr)) { printf("Initialize %08lx\n", hr); return 1; }
    DWORD t0 = GetTickCount();
    HBITMAP bmp = nullptr;
    WTS_ALPHATYPE at;
    hr = tp->GetThumbnail(size, &bmp, &at);
    printf("GetThumbnail %08lx alpha=%d %lu ms\n", hr, (int)at, GetTickCount() - t0);
    if (FAILED(hr)) return 1;
    bool ok = save_png(bmp, out, at == WTSAT_ARGB);
    DeleteObject(bmp);
    iwf->Release();
    tp->Release();
    return ok ? 0 : 1;
}

static std::string u8(const std::wstring& w);

static int menu(const wchar_t* dll, const wchar_t* verb, wchar_t** files, int n) {
    static const CLSID CLSID_LabelMenu = {0x76923fd5, 0x51fd, 0x4eff, {0x80, 0x7b, 0x47, 0x3e, 0xdb, 0x6d, 0x59, 0x36}};
    static const IID IID_ShellExtInit = {0x000214e8, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
    static const IID IID_ContextMenu = {0x000214e4, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
    // CF_HDROP を自分で組む
    size_t chars = 1;
    std::vector<std::wstring> full;
    for (int i = 0; i < n; i++) {
        wchar_t buf[MAX_PATH * 2];
        GetFullPathNameW(files[i], MAX_PATH * 2, buf, nullptr);
        full.push_back(buf);
        chars += full.back().size() + 1;
    }
    HGLOBAL g = GlobalAlloc(GHND, sizeof(DROPFILES) + chars * sizeof(wchar_t));
    DROPFILES* df = (DROPFILES*)GlobalLock(g);
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    wchar_t* p = (wchar_t*)(df + 1);
    for (auto& f : full) { memcpy(p, f.c_str(), (f.size() + 1) * sizeof(wchar_t)); p += f.size() + 1; }
    *p = 0;
    GlobalUnlock(g);
    IDataObject* data = nullptr;
    HRESULT hr = SHCreateDataObject(nullptr, 0, nullptr, nullptr, IID_IDataObject, (void**)&data);
    if (FAILED(hr)) { printf("dataobject %08lx\n", hr); return 1; }
    FORMATETC fe = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM sm = {};
    sm.tymed = TYMED_HGLOBAL;
    sm.hGlobal = g;
    hr = data->SetData(&fe, &sm, TRUE);
    if (FAILED(hr)) { printf("SetData %08lx\n", hr); return 1; }
    IShellExtInit* init = nullptr;
    hr = create_from_dll(dll, CLSID_LabelMenu, IID_ShellExtInit, (void**)&init);
    if (FAILED(hr)) { printf("create %08lx\n", hr); return 1; }
    hr = init->Initialize(nullptr, data, nullptr);
    printf("Initialize %08lx\n", hr);
    if (FAILED(hr)) return 1;
    IContextMenu* cm = nullptr;
    init->QueryInterface(IID_ContextMenu, (void**)&cm);
    HMENU m = CreatePopupMenu();
    hr = cm->QueryContextMenu(m, 0, 100, 0x7fff, CMF_NORMAL);
    printf("QueryContextMenu %08lx (%d ids)\n", hr, (int)HRESULT_CODE(hr));
    if (std::wstring(verb) == L"list") {
        int top = GetMenuItemCount(m);
        for (int i = 0; i < top; i++) {
            wchar_t t[128] = {};
            GetMenuStringW(m, i, t, 128, MF_BYPOSITION);
            printf("%s\n", u8(t).c_str());
            HMENU sub = GetSubMenu(m, i);
            for (int j = 0; sub && j < GetMenuItemCount(sub); j++) {
                wchar_t s2[128] = {};
                GetMenuStringW(sub, j, s2, 128, MF_BYPOSITION);
                UINT st = GetMenuState(sub, j, MF_BYPOSITION);
                printf("  %u %s%s\n", GetMenuItemID(sub, j), u8(s2).c_str(), (st & MF_CHECKED) ? " [x]" : "");
            }
        }
    } else {
        std::string v = "tvplabel." + u8(verb);
        CMINVOKECOMMANDINFO ici = {};
        ici.cbSize = sizeof(ici);
        ici.lpVerb = v.c_str();
        ici.nShow = SW_SHOWNORMAL;
        hr = cm->InvokeCommand(&ici);
        printf("InvokeCommand %s %08lx\n", v.c_str(), hr);
        Sleep(1500);   // 後ろで回るキャッシュの作り直しを待つ
    }
    DestroyMenu(m);
    cm->Release();
    init->Release();
    data->Release();
    return SUCCEEDED(hr) ? 0 : 1;
}

static int shell(const wchar_t* file, const wchar_t* out, int size) {
    IShellItemImageFactory* f = nullptr;
    HRESULT hr = SHCreateItemFromParsingName(file, nullptr, IID_Tp_ShellItemImageFactory, (void**)&f);
    if (FAILED(hr)) { printf("item %08lx\n", hr); return 1; }
    SIZE sz = {size, size};
    HBITMAP bmp = nullptr;
    DWORD t0 = GetTickCount();
    hr = f->GetImage(sz, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &bmp);
    printf("GetImage %08lx %lu ms\n", hr, GetTickCount() - t0);
    f->Release();
    if (FAILED(hr)) return 1;
    bool ok = save_png(bmp, out, true);
    DeleteObject(bmp);
    return ok ? 0 : 1;
}

static int preview(const wchar_t* dll, const wchar_t* file, const wchar_t* out, int w, int h) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"TvppTestHost";
    RegisterClassW(&wc);
    HWND host = CreateWindowExW(0, wc.lpszClassName, L"host", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, w + 40, h + 60, nullptr, nullptr, wc.hInstance, nullptr);
    IPreviewHandler* ph = nullptr;
    HRESULT hr = create_from_dll(dll, CLSID_TvppPreview, IID_Tp_PreviewHandler, (void**)&ph);
    if (FAILED(hr)) { printf("create %08lx\n", hr); return 1; }
    IInitializeWithStream* iws = nullptr;
    ph->QueryInterface(IID_Tp_InitializeWithStream, (void**)&iws);
    IStream* s = nullptr;
    hr = SHCreateStreamOnFileEx(file, STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, nullptr, &s);
    if (FAILED(hr)) { printf("stream %08lx\n", hr); return 1; }
    iws->Initialize(s, STGM_READ);
    IPreviewHandlerVisuals* vis = nullptr;
    if (SUCCEEDED(ph->QueryInterface(IID_Tp_PreviewHandlerVisuals, (void**)&vis))) {
        vis->SetBackgroundColor(RGB(32, 32, 32));
        vis->Release();
    }
    RECT rc = {0, 0, w, h};
    ph->SetWindow(host, &rc);
    DWORD t0 = GetTickCount();
    hr = ph->DoPreview();
    printf("DoPreview %08lx %lu ms\n", hr, GetTickCount() - t0);
    MSG msg;
    for (int i = 0; i < 50; i++) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(10);
    }
    UpdateWindow(host);
    HDC hdc = GetDC(host);
    HDC mdc = CreateCompatibleDC(hdc);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits;
    HBITMAP bmp = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(mdc, bmp);
    BitBlt(mdc, 0, 0, w, h, hdc, 0, 0, SRCCOPY);
    SelectObject(mdc, old);
    DeleteDC(mdc);
    ReleaseDC(host, hdc);
    bool ok = save_png(bmp, out, false);
    ph->Unload();
    ph->Release();
    iws->Release();
    DestroyWindow(host);
    return ok ? 0 : 1;
}

static std::string u8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

// 版を上げたあと、前の版の絵がキャッシュに残っている .tvpp を作り直す（エクスプローラーは F5 で読み直す）
static int refresh(const wchar_t* dir, const wchar_t* sizes) {
    static const CLSID CLSID_Tp_LocalThumbnailCache = {0x50ef4544, 0xac9f, 0x4a8e, {0xb2, 0x1b, 0x8a, 0x26, 0x18, 0x0d, 0xb1, 0x3f}};
    static const IID IID_Tp_ThumbnailCache = {0xf676c15d, 0x596a, 0x4ce2, {0x82, 0x34, 0x33, 0x99, 0x6f, 0x44, 0x5d, 0xb1}};
    static const IID IID_Tp_ShellItem = {0x43826d1e, 0xe718, 0x42ee, {0xbc, 0x55, 0xa1, 0xe2, 0x61, 0xc3, 0x7b, 0xfe}};
    std::vector<int> sz;
    for (const wchar_t* p = sizes; *p;) {
        int v = _wtoi(p);
        if (v >= 16 && v <= 2560) sz.push_back(v);
        while (*p && *p != L',') p++;
        if (*p) p++;
    }
    if (sz.empty()) { printf("sizes?\n"); return 2; }
    IThumbnailCache* tc = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_Tp_LocalThumbnailCache, nullptr, CLSCTX_INPROC_SERVER, IID_Tp_ThumbnailCache, (void**)&tc);
    if (FAILED(hr)) { printf("cache %08lx\n", hr); return 1; }
    std::wstring base(dir);
    if (!base.empty() && base.back() != L'\\') base += L'\\';
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((base + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) { printf("dir %lu\n", GetLastError()); tc->Release(); return 1; }
    int files = 0, errors = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (lstrcmpiW(PathFindExtensionW(fd.cFileName), L".tvpp") != 0) continue;   // 「.tvpp.日付」のバックアップは外す
        std::wstring path = base + fd.cFileName;
        IShellItem* item = nullptr;
        if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_Tp_ShellItem, (void**)&item))) { errors++; continue; }
        files++;
        for (int s : sz) {
            ISharedBitmap* b = nullptr;
            DWORD t0 = GetTickCount();
            HRESULT r = tc->GetThumbnail(item, s, WTS_FORCEEXTRACTION, &b, nullptr, nullptr);
            if (b) b->Release();
            if (FAILED(r)) errors++;
            printf("%s %d %08lx %lu ms\n", u8(fd.cFileName).c_str(), s, r, GetTickCount() - t0);
        }
        item->Release();
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    tc->Release();
    printf("%d files, %d errors\n", files, errors);
    return errors ? 1 : 0;
}

// ---------------------------------------------------------------- play: プレビューの窓の再生を試す
#define WM_TVPTHUMB_STATE (WM_APP + 0x54)   // src/preview.h と同じ
#define WM_TVPTHUMB_DIAG (WM_APP + 0x55)

// WM_TVPTHUMB_DIAG のビット（src/preview.h の DIAG_*）を名前で出す
static std::string diag_text(LRESULT v) {
    static const struct { LRESULT bit; const char* name; } names[] = {
        {0x1, "init-stream"}, {0x2, "init-file"}, {0x4, "init-item"}, {0x10, "stat"}, {0x20, "stat-name"}, {0x40, "stat-fullpath"},
        {0x100, "file-open"}, {0x200, "file-size-ok"}, {0x400, "file-player-failed"}, {0x1000, "proxy"}, {0x2000, "free-threaded"},
        {0x4000, "imarshal"}, {0x8000, "reader"}, {0x10000, "reader-player-failed"}, {0x20000, "pump"}, {0x40000, "pump-player-failed"},
    };
    std::string t;
    for (auto& n : names)
        if (v & n.bit) t += (t.empty() ? "" : " ") + std::string(n.name);
    char hex[32];
    snprintf(hex, sizeof hex, "0x%lx", (unsigned long)v);
    return t.empty() ? hex : t + " (" + hex + ")";
}

static void print_diag(HWND child) {
    DWORD_PTR v = 0;
    if (!SendMessageTimeoutW(child, WM_TVPTHUMB_DIAG, 0, 0, SMTO_BLOCK, 5000, &v)) {
        printf("diag: no answer\n");
        return;
    }
    printf("diag: %s\n", diag_text((LRESULT)v).c_str());
}

// 窓を持つプロセスが読み込んでいる tvpthumb の DLL（prevhost.exe がどの版を使っているか）
static void print_modules(HWND child) {
    DWORD pid = 0;
    GetWindowThreadProcessId(child, &pid);
    HANDLE ph = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!ph) {
        printf("modules: cannot open pid %lu\n", pid);
        return;
    }
    wchar_t exe[MAX_PATH] = L"?";
    DWORD n = MAX_PATH;
    QueryFullProcessImageNameW(ph, 0, exe, &n);
    printf("process: pid %lu %s\n", pid, u8(exe).c_str());
    HMODULE mods[1024];
    DWORD got = 0;
    if (EnumProcessModulesEx(ph, mods, sizeof mods, &got, LIST_MODULES_ALL)) {
        for (DWORD i = 0; i < got / sizeof(HMODULE) && i < 1024; i++) {
            wchar_t name[MAX_PATH];
            if (!GetModuleFileNameExW(ph, mods[i], name, MAX_PATH)) continue;
            std::wstring low(name);
            for (auto& c : low) c = towlower(c);
            if (low.find(L"tvpthumb") != std::wstring::npos) printf("module: %s\n", u8(name).c_str());
        }
    }
    CloseHandle(ph);
}

// Stat でファイル名だけを返す IStream（エクスプローラーから渡されるストリームをまねる）
struct NamelessStream : IStream {
    LONG ref = 1;
    IStream* s;
    std::wstring name;
    NamelessStream(IStream* s_, const std::wstring& n) : s(s_), name(n) {}
    virtual ~NamelessStream() { s->Release(); }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        static const IID IID_Seq = {0x0c733a30, 0x2a1c, 0x11ce, {0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d}};
        static const IID IID_Str = {0x0000000c, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_Tp_Unknown || riid == IID_Seq || riid == IID_Str) {
            *ppv = static_cast<IStream*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&ref); }
    IFACEMETHODIMP_(ULONG) Release() {
        LONG r = InterlockedDecrement(&ref);
        if (!r) delete this;
        return r;
    }
    IFACEMETHODIMP Read(void* pv, ULONG cb, ULONG* got) { return s->Read(pv, cb, got); }
    IFACEMETHODIMP Write(const void*, ULONG, ULONG*) { return STG_E_ACCESSDENIED; }
    IFACEMETHODIMP Seek(LARGE_INTEGER d, DWORD o, ULARGE_INTEGER* np) { return s->Seek(d, o, np); }
    IFACEMETHODIMP SetSize(ULARGE_INTEGER) { return E_NOTIMPL; }
    IFACEMETHODIMP CopyTo(IStream* t, ULARGE_INTEGER cb, ULARGE_INTEGER* r, ULARGE_INTEGER* w) { return s->CopyTo(t, cb, r, w); }
    IFACEMETHODIMP Commit(DWORD) { return S_OK; }
    IFACEMETHODIMP Revert() { return E_NOTIMPL; }
    IFACEMETHODIMP LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) { return STG_E_INVALIDFUNCTION; }
    IFACEMETHODIMP UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) { return STG_E_INVALIDFUNCTION; }
    IFACEMETHODIMP Stat(STATSTG* st, DWORD flag) {
        HRESULT hr = s->Stat(st, STATFLAG_NONAME);
        if (SUCCEEDED(hr) && !(flag & STATFLAG_NONAME)) {
            st->pwcsName = (LPOLESTR)CoTaskMemAlloc((name.size() + 1) * sizeof(wchar_t));
            if (st->pwcsName) memcpy(st->pwcsName, name.c_str(), (name.size() + 1) * sizeof(wchar_t));
        }
        return hr;
    }
    IFACEMETHODIMP Clone(IStream**) { return E_NOTIMPL; }
};

// 別のスレッド（STA、メッセージを回し続ける）でストリームを作り、こちらへマーシャルして渡す
struct StreamThread {
    HANDLE quit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    IStream* marshaled = nullptr;
    std::thread th;
    bool start(const wchar_t* file) {
        std::wstring path(file);
        th = std::thread([this, path] {
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            IStream* s = nullptr;
            NamelessStream* ns = nullptr;
            if (SUCCEEDED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, nullptr, &s))) {
                ns = new NamelessStream(s, PathFindFileNameW(path.c_str()));
                if (FAILED(CoMarshalInterThreadInterfaceInStream(IID_IStream, static_cast<IStream*>(ns), &marshaled))) marshaled = nullptr;
            }
            SetEvent(ready);
            while (MsgWaitForMultipleObjects(1, &quit, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1) {
                MSG m;
                while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
            }
            if (ns) ns->Release();
            CoUninitialize();
        });
        WaitForSingleObject(ready, INFINITE);
        return marshaled != nullptr;
    }
    IStream* take() {
        IStream* s = nullptr;
        if (FAILED(CoGetInterfaceAndReleaseStream(marshaled, IID_IStream, (void**)&s))) s = nullptr;
        marshaled = nullptr;
        return s;
    }
    ~StreamThread() {
        SetEvent(quit);
        if (th.joinable()) th.join();
        CloseHandle(quit);
        CloseHandle(ready);
    }
};

static void pump(DWORD ms) {
    DWORD t0 = GetTickCount();
    MSG msg;
    do {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(5);
    } while (GetTickCount() - t0 < ms);
}

static bool snap(HWND host, int w, int h, const std::wstring& path) {
    RedrawWindow(host, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    HDC hdc = GetDC(host);
    HDC mdc = CreateCompatibleDC(hdc);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits;
    HBITMAP bmp = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(mdc, bmp);
    BitBlt(mdc, 0, 0, w, h, hdc, 0, 0, SRCCOPY);
    SelectObject(mdc, old);
    DeleteDC(mdc);
    ReleaseDC(host, hdc);
    bool ok = save_png(bmp, path.c_str(), false);
    DeleteObject(bmp);
    return ok;
}

static void print_state(const char* what, LRESULT v) {
    if (v == -1) {
        printf("%-28s not playing\n", what);
        return;
    }
    int k = (int)((v >> 28) & 3);
    printf("%-28s frame %4d %s%s\n", what, (int)(v & 0xffffff), (v & 0x40000000) ? "playing" : "paused",
           k == 1 ? " (file)" : k == 2 ? " (stream)" : k == 3 ? " (pump)" : "");
}

// プレビューに .tvpp を渡す（how: file・proxy・local・path・item・host）。keep に放すものを積む
struct Given {
    StreamThread st;
    std::vector<IUnknown*> keep;
    ~Given() {
        for (auto* u : keep) u->Release();
    }
};

static bool give(IPreviewHandler* ph, const wchar_t* file, std::wstring how, Given& g) {
    HRESULT hr;
    if (how == L"auto") {
        // シェルと同じく、使える初期化方法を IInitializeWithStream → IInitializeWithItem → IInitializeWithFile の順に選ぶ
        static const IID* order[] = {&IID_Tp_InitializeWithStream, &IID_Tp_InitializeWithItem, &IID_Tp_InitializeWithFile};
        static const wchar_t* names[] = {L"file", L"item", L"path"};
        how.clear();
        for (int i = 0; i < 3 && how.empty(); i++) {
            IUnknown* u = nullptr;
            if (SUCCEEDED(ph->QueryInterface(*order[i], (void**)&u)) && u) {
                u->Release();
                how = names[i];
            }
        }
        if (how.empty()) { printf("no initialize interface\n"); return false; }
        printf("initialize: %s\n", how == L"file" ? "stream" : how == L"item" ? "item" : "file path");
    }
    if (how == L"path") {
        IInitializeWithFile* iwf = nullptr;
        if (FAILED(hr = ph->QueryInterface(IID_Tp_InitializeWithFile, (void**)&iwf))) { printf("QI file %08lx\n", hr); return false; }
        hr = iwf->Initialize(file, STGM_READ);
        iwf->Release();
        if (FAILED(hr)) { printf("Initialize(file) %08lx\n", hr); return false; }
        return true;
    }
    if (how == L"item") {
        IShellItem* item = nullptr;
        if (FAILED(hr = SHCreateItemFromParsingName(file, nullptr, IID_IShellItem, (void**)&item))) { printf("item %08lx\n", hr); return false; }
        g.keep.push_back(item);
        IInitializeWithItem* iwi = nullptr;
        if (FAILED(hr = ph->QueryInterface(IID_Tp_InitializeWithItem, (void**)&iwi))) { printf("QI item %08lx\n", hr); return false; }
        hr = iwi->Initialize(item, STGM_READ);
        iwi->Release();
        if (FAILED(hr)) { printf("Initialize(item) %08lx\n", hr); return false; }
        return true;
    }
    IInitializeWithStream* iws = nullptr;
    if (FAILED(hr = ph->QueryInterface(IID_Tp_InitializeWithStream, (void**)&iws))) { printf("QI stream %08lx\n", hr); return false; }
    g.keep.push_back(iws);
    IStream* s = nullptr;
    if (how == L"proxy") {
        if (!g.st.start(file) || !(s = g.st.take())) { printf("proxy stream failed\n"); return false; }
    } else {
        if (FAILED(hr = SHCreateStreamOnFileEx(file, STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, nullptr, &s))) { printf("stream %08lx\n", hr); return false; }
        if (how == L"local") s = new NamelessStream(s, PathFindFileNameW(file));   // s の参照は NamelessStream が持つ
    }
    g.keep.push_back(s);
    if (FAILED(hr = iws->Initialize(s, STGM_READ))) { printf("Initialize(stream) %08lx\n", hr); return false; }
    return true;
}

static int play(const wchar_t* dll, const wchar_t* file, const wchar_t* out, int w, int h, const std::wstring& how) {
    bool oop = how == L"host";
    WNDCLASSW wc = {};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"TvppPlayHost";
    RegisterClassW(&wc);
    RECT wr = {0, 0, w, h};
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
    HWND host = CreateWindowExW(0, wc.lpszClassName, L"host", WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, wr.right - wr.left,
                                wr.bottom - wr.top, nullptr, nullptr, wc.hInstance, nullptr);
    IPreviewHandler* ph = nullptr;
    HRESULT hr = oop ? CoCreateInstance(CLSID_TvppPreview, nullptr, CLSCTX_LOCAL_SERVER, IID_Tp_PreviewHandler, (void**)&ph)
                     : create_from_dll(dll, CLSID_TvppPreview, IID_Tp_PreviewHandler, (void**)&ph);
    if (FAILED(hr)) { printf("create %08lx\n", hr); return 1; }
    Given given;
    if (!give(ph, file, oop ? L"auto" : how, given)) return 1;
    IPreviewHandlerVisuals* vis = nullptr;
    if (SUCCEEDED(ph->QueryInterface(IID_Tp_PreviewHandlerVisuals, (void**)&vis))) {
        vis->SetBackgroundColor(RGB(32, 32, 32));
        vis->Release();
    }
    RECT rc = {0, 0, w, h};
    ph->SetWindow(host, &rc);
    DWORD t0 = GetTickCount();
    hr = ph->DoPreview();
    printf("DoPreview %08lx %lu ms\n", hr, GetTickCount() - t0);
    HWND child = FindWindowExW(host, nullptr, L"TvppThumbPreview", nullptr);
    if (!child) { printf("no preview window\n"); return 1; }
    print_diag(child);
    if (oop) print_modules(child);
    auto state = [&](const char* what) {
        DWORD_PTR v = (DWORD_PTR)-1;
        if (!SendMessageTimeoutW(child, WM_TVPTHUMB_STATE, 0, 0, SMTO_BLOCK, 5000, &v)) v = (DWORD_PTR)-1;
        print_state(what, (LRESULT)v);
        return (LRESULT)v == -1 ? -1 : (int)(v & 0xffffff);
    };
    int fails = 0;
    auto expect = [&](bool ok, const char* what) {
        if (!ok) { printf("  NG: %s\n", what); fails++; }
    };
    int n = 0;
    std::wstring base(out);
    state("start");
    pump(1000);
    int a = state("after 1 s");
    pump(1000);
    int b = state("after 2 s");
    expect(a >= 0 && b > a, "再生で進む");
    snap(host, w, h, base + L"_1.png");
    // 絵の真ん中をクリック → 一時停止
    PostMessageW(child, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(w / 2, h / 2));
    PostMessageW(child, WM_LBUTTONUP, 0, MAKELPARAM(w / 2, h / 2));
    pump(100);
    int c = state("click picture");
    pump(500);
    int d = state("+0.5 s");
    expect(c == d, "クリックで止まる");
    SendMessageW(child, WM_KEYDOWN, VK_RIGHT, 0);
    SendMessageW(child, WM_KEYDOWN, VK_RIGHT, 0);
    SendMessageW(child, WM_KEYDOWN, VK_RIGHT, 0);
    pump(400);
    expect(state("right x3") == d + 3, "→ で 1 コマずつ進む");
    SendMessageW(child, WM_KEYDOWN, VK_LEFT, 0);
    pump(300);
    expect(state("left") == d + 2, "← で戻る");
    SendMessageW(child, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)(short)-240), MAKELPARAM(w / 2, h / 2));
    pump(300);
    expect(state("wheel down x2") == d + 4, "ホイールで進む");
    SendMessageW(child, WM_KEYDOWN, VK_HOME, 0);
    pump(300);
    expect(state("home") == 0, "Home で頭へ");
    // バーの真ん中（絵は 16:9 で真ん中、バーはその下 6 px・太さ 4 px、窓のふち 8 px）
    {
        int bw = w - 16, bh = h - 16 - 10;
        int pw = bw, ph2 = (int)(bw * 9.0 / 16 + 0.5);
        if (ph2 > bh) { ph2 = bh; pw = (int)(bh * 16.0 / 9 + 0.5); }
        int y = (h - (ph2 + 10)) / 2 + ph2 + 6 + 2, x = (w - pw) / 2 + pw / 2;
        PostMessageW(child, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
        PostMessageW(child, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
        pump(800);
        n = state("click bar middle");
    }
    SendMessageW(child, WM_KEYDOWN, VK_SPACE, 0);
    pump(1000);
    int e = state("space, +1 s");
    expect(e > n, "スペースで再生に戻る");
    snap(host, w, h, base + L"_2.png");
    RECT small = {0, 0, w / 2, h / 2};
    ph->SetRect(&small);
    pump(800);
    state("smaller");
    snap(host, w, h, base + L"_3.png");
    RECT tall = {0, 0, w / 2, h};
    ph->SetRect(&tall);
    pump(800);
    state("tall");
    snap(host, w, h, base + L"_4.png");
    ph->SetRect(&rc);
    pump(800);
    state("back");
    t0 = GetTickCount();
    ph->Unload();
    printf("Unload %lu ms\n", GetTickCount() - t0);
    ph->Release();
    DestroyWindow(host);
    printf("%s\n", fails ? "NG" : "OK");
    return fails ? 1 : 0;
}

static int cycle(const wchar_t* dll, const wchar_t* file, int times) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"TvppCycleHost";
    RegisterClassW(&wc);
    HWND host = CreateWindowExW(0, wc.lpszClassName, L"host", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 800, 600, nullptr, nullptr, wc.hInstance, nullptr);
    DWORD worst = 0, t_all = GetTickCount();
    for (int i = 0; i < times; i++) {
        static const wchar_t* kinds[] = {L"file", L"proxy", L"local"};
        IPreviewHandler* ph = nullptr;
        if (FAILED(create_from_dll(dll, CLSID_TvppPreview, IID_Tp_PreviewHandler, (void**)&ph))) { printf("create failed\n"); return 1; }
        Given given;
        if (!give(ph, file, kinds[i % 3], given)) return 1;
        RECT rc = {0, 0, 300 + (i * 37) % 500, 200 + (i * 53) % 400};
        ph->SetWindow(host, &rc);
        ph->DoPreview();
        pump((i * 71) % 400);
        if (i % 3 == 0) {
            RECT r2 = {0, 0, rc.right / 2 + 20, rc.bottom / 2 + 20};
            ph->SetRect(&r2);
            pump((i * 29) % 250);
        }
        DWORD t0 = GetTickCount();
        ph->Unload();
        DWORD dt = GetTickCount() - t0;
        worst = std::max(worst, dt);
        ph->Release();
    }
    printf("%d cycles %lu ms, slowest Unload %lu ms\n", times, GetTickCount() - t_all, worst);
    DestroyWindow(host);
    return 0;
}

// いま開いているプレビューの窓（クラス TvppThumbPreview）を、ほかのプロセスのものも含めて探す
static BOOL CALLBACK find_child(HWND h, LPARAM lp) {
    wchar_t cls[64];
    if (GetClassNameW(h, cls, 64) && lstrcmpW(cls, L"TvppThumbPreview") == 0) ((std::vector<HWND>*)lp)->push_back(h);
    return TRUE;
}

static BOOL CALLBACK find_top(HWND h, LPARAM lp) {
    find_child(h, lp);
    EnumChildWindows(h, find_child, lp);
    return TRUE;
}

static int probe(int secs, HWND top) {
    std::vector<HWND> found;
    if (top) EnumChildWindows(top, find_child, (LPARAM)&found);   // その窓の中だけ
    else EnumWindows(find_top, (LPARAM)&found);
    if (found.empty()) { printf("no preview window\n"); return 1; }
    int bad = 0;
    for (HWND h : found) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        wchar_t exe[MAX_PATH] = L"?";
        HANDLE ph = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (ph) {
            DWORD n = MAX_PATH;
            QueryFullProcessImageNameW(ph, 0, exe, &n);
            CloseHandle(ph);
        }
        RECT rc = {};
        GetClientRect(h, &rc);
        printf("window %p  pid %lu  %s  %ldx%ld\n", (void*)h, pid, u8(PathFindFileNameW(exe)).c_str(), rc.right, rc.bottom);
        print_diag(h);
        print_modules(h);
        DWORD_PTR a = (DWORD_PTR)-1, b = (DWORD_PTR)-1;
        if (!SendMessageTimeoutW(h, WM_TVPTHUMB_STATE, 0, 0, SMTO_BLOCK, 5000, &a)) a = (DWORD_PTR)-1;
        print_state("  now", (LRESULT)a);
        Sleep(secs * 1000);
        if (!SendMessageTimeoutW(h, WM_TVPTHUMB_STATE, 0, 0, SMTO_BLOCK, 5000, &b)) b = (DWORD_PTR)-1;
        char what[32];
        snprintf(what, sizeof what, "  after %d s", secs);
        print_state(what, (LRESULT)b);
        if ((LRESULT)a == -1 || (LRESULT)b == -1) bad++;
    }
    return bad ? 1 : 0;
}

// ---------------------------------------------------------------- capi: QuickLook 用の C の関数
typedef void*(__stdcall* OpenFn)(const wchar_t*);
typedef void(__stdcall* CloseFn)(void*);
typedef int(__stdcall* IntFn)(void*);
typedef double(__stdcall* DblFn)(void*);
typedef int(__stdcall* CutFn)(void*, int, int*, int*, int*, int*, wchar_t*, int);
typedef void(__stdcall* SizeFn)(void*, int, int);
typedef void(__stdcall* FromFn)(void*, int);
typedef int(__stdcall* FrameFn)(void*, int, int, void*, int, int, int, int*, int*);

static int capi(const wchar_t* dll, const wchar_t* file, const wchar_t* out, int w, int h) {
    HMODULE m = LoadLibraryW(dll);
    if (!m) { printf("LoadLibrary failed %lu\n", GetLastError()); return 1; }
    auto open = (OpenFn)GetProcAddress(m, "TvpOpen");
    auto close = (CloseFn)GetProcAddress(m, "TvpClose");
    auto count = (IntFn)GetProcAddress(m, "TvpCount");
    auto fps = (DblFn)GetProcAddress(m, "TvpFps");
    auto aspect = (DblFn)GetProcAddress(m, "TvpAspect");
    auto ncut = (IntFn)GetProcAddress(m, "TvpCutCount");
    auto cut = (CutFn)GetProcAddress(m, "TvpCut");
    auto setsize = (SizeFn)GetProcAddress(m, "TvpSetSize");
    auto from = (FromFn)GetProcAddress(m, "TvpPlayFrom");
    auto frame = (FrameFn)GetProcAddress(m, "TvpFrame");
    if (!open || !close || !count || !fps || !aspect || !ncut || !cut || !setsize || !from || !frame) { printf("exports missing\n"); return 1; }
    DWORD t0 = GetTickCount();
    void* hd = open(file);
    if (!hd) { printf("TvpOpen failed\n"); return 1; }
    int n = count(hd);
    printf("open %lu ms, %d frames, fps %.2f, aspect %.4f\n", GetTickCount() - t0, n, fps(hd), aspect(hd));
    setsize(hd, w, h);
    for (int i = 0; i < ncut(hd); i++) {
        int s0, f, cw, ch;
        wchar_t name[64];
        cut(hd, i, &s0, &f, &cw, &ch, name, 64);
        printf("  %s start %d frames %d %dx%d\n", u8(name).c_str(), s0, f, cw, ch);
    }
    FILE* fo = _wfopen(out, L"wb");
    if (!fo) { printf("open out failed\n"); close(hd); return 1; }
    std::vector<uint8_t> buf((size_t)w * h * 4);
    int late = 0;
    t0 = GetTickCount();
    for (int g = 0; g < n; g++) {
        int ow = 0, oh = 0;
        int r = frame(hd, g, 0, buf.data(), w * 4, w, h, &ow, &oh);
        if (r == 0) {
            late++;
            r = frame(hd, g, 1, buf.data(), w * 4, w, h, &ow, &oh);
        }
        if (r != 1) { printf("frame %d failed (%d)\n", g, r); fclose(fo); close(hd); return 1; }
        for (int y = 0; y < oh; y++) fwrite(&buf[(size_t)y * w * 4], 1, (size_t)ow * 4, fo);
        from(hd, g + 1);
    }
    printf("%d frames %lu ms, %d not ready\n", n, GetTickCount() - t0, late);
    fclose(fo);
    t0 = GetTickCount();
    close(hd);
    printf("close %lu ms\n", GetTickCount() - t0);
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);   // 途中で止まっても、そこまでの出力を残す
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int rc = 2;
    std::wstring mode = argc > 1 ? argv[1] : L"";
    if (mode == L"direct" && argc >= 5) rc = direct(argv[2], argv[3], argv[4], argc > 5 ? _wtoi(argv[5]) : 256);
    else if (mode == L"shell" && argc >= 4) rc = shell(argv[2], argv[3], argc > 4 ? _wtoi(argv[4]) : 256);
    else if (mode == L"preview" && argc >= 5) rc = preview(argv[2], argv[3], argv[4], argc > 5 ? _wtoi(argv[5]) : 800, argc > 6 ? _wtoi(argv[6]) : 600);
    else if (mode == L"menu" && argc >= 5) rc = menu(argv[2], argv[3], argv + 4, argc - 4);
    else if (mode == L"refresh" && argc >= 3) rc = refresh(argv[2], argc > 3 ? argv[3] : L"96,256");
    else if (mode == L"play" && argc >= 5)
        rc = play(argv[2], argv[3], argv[4], argc > 6 ? _wtoi(argv[5]) : 960, argc > 6 ? _wtoi(argv[6]) : 600, argc > 7 ? argv[7] : L"");
    else if (mode == L"probe") rc = probe(argc > 2 ? std::max(1, _wtoi(argv[2])) : 2, argc > 3 ? (HWND)(INT_PTR)_wtoi64(argv[3]) : nullptr);
    else if (mode == L"capi" && argc >= 7) rc = capi(argv[2], argv[3], argv[4], _wtoi(argv[5]), _wtoi(argv[6]));
    else if (mode == L"cycle" && argc >= 4) rc = cycle(argv[2], argv[3], argc > 4 ? _wtoi(argv[4]) : 20);
    else printf("usage: direct DLL FILE OUT [size] | shell FILE OUT [size] | preview DLL FILE OUT [w h] | play DLL FILE OUT [w h] [file|proxy|local|path|item|auto|host] | probe [secs [hwnd]] | capi DLL FILE OUT w h | cycle DLL FILE [n] | refresh DIR [sizes] | menu DLL VERB FILE...\n");
    CoUninitialize();
    return rc;
}
