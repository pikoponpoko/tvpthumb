// 動作確認用（Windows・Wine）。結果は PNG に書く
//   tvpthumb_test direct DLL FILE.tvpp OUT.png [大きさ]   DLL を直接読んでサムネイルを作る
//   tvpthumb_test shell FILE.tvpp OUT.png [大きさ]        登録済みのシェル（エクスプローラーと同じ道）でサムネイルを取る
//   tvpthumb_test preview DLL FILE.tvpp OUT.png [幅 高さ]  プレビューの窓を作って描かれた絵を撮る
//   tvpthumb_test refresh フォルダー [大きさ,…]            フォルダーの .tvpp のサムネイルを作り直してシェルのキャッシュに入れ直す（.tvpp には触らない）
//   tvpthumb_test menu DLL VERB FILE…                     右クリックの「ラベル」を呼ぶ（VERB は red … gray、none で外す、list でメニューの中身）
#include <windows.h>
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

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int rc = 2;
    std::wstring mode = argc > 1 ? argv[1] : L"";
    if (mode == L"direct" && argc >= 5) rc = direct(argv[2], argv[3], argv[4], argc > 5 ? _wtoi(argv[5]) : 256);
    else if (mode == L"shell" && argc >= 4) rc = shell(argv[2], argv[3], argc > 4 ? _wtoi(argv[4]) : 256);
    else if (mode == L"preview" && argc >= 5) rc = preview(argv[2], argv[3], argv[4], argc > 5 ? _wtoi(argv[5]) : 800, argc > 6 ? _wtoi(argv[6]) : 600);
    else if (mode == L"menu" && argc >= 5) rc = menu(argv[2], argv[3], argv + 4, argc - 4);
    else if (mode == L"refresh" && argc >= 3) rc = refresh(argv[2], argc > 3 ? argv[3] : L"96,256");
    else printf("usage: direct DLL FILE OUT [size] | shell FILE OUT [size] | preview DLL FILE OUT [w h] | refresh DIR [sizes] | menu DLL VERB FILE...\n");
    CoUninitialize();
    return rc;
}
