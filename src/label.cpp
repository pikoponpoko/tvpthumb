// .tvpp のラベル: 記録（labels.txt）・サムネイルの色枠・右クリックのメニュー
#include "label.h"

#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <thumbcache.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <new>
#include <unordered_map>

#include "iids.h"

void dll_addref();
void dll_release();

namespace label {

static const Color COLORS[COUNT] = {
    {"red", RGB(0xE5, 0x39, 0x35), L"赤", L"Red"},
    {"orange", RGB(0xFB, 0x8C, 0x00), L"オレンジ", L"Orange"},
    {"yellow", RGB(0xFD, 0xD8, 0x35), L"黄", L"Yellow"},
    {"green", RGB(0x43, 0xA0, 0x47), L"緑", L"Green"},
    {"blue", RGB(0x1E, 0x88, 0xE5), L"青", L"Blue"},
    {"purple", RGB(0x8E, 0x24, 0xAA), L"紫", L"Purple"},
    {"gray", RGB(0x75, 0x75, 0x75), L"グレー", L"Gray"},
};

const Color& color(int id) { return COLORS[std::max(1, std::min(COUNT, id)) - 1]; }

int from_key(const std::string& key) {
    for (int i = 0; i < COUNT; i++)
        if (key == COLORS[i].key) return i + 1;
    return 0;
}

// ---------------------------------------------------------------- 文字列
static std::string to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

static std::wstring from_utf8(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

// \\?\ を外し、/ を \ に、大文字にそろえる（NTFS の名前は大文字小文字を区別しない）
std::string normalize_key(const std::wstring& path) {
    std::wstring p = path;
    if (p.rfind(L"\\\\?\\UNC\\", 0) == 0) p = L"\\\\" + p.substr(8);
    else if (p.rfind(L"\\\\?\\", 0) == 0) p = p.substr(4);
    std::replace(p.begin(), p.end(), L'/', L'\\');
    if (!p.empty()) CharUpperBuffW(&p[0], (DWORD)p.size());
    return to_utf8(p);
}

// 1 行に「色<TAB>パス」。# で始まる行は読み飛ばす
std::string serialize(const std::vector<std::pair<std::wstring, int>>& entries) {
    std::string out = "# TVPthumb labels 1\r\n";
    for (auto& e : entries) {
        if (e.second < 1 || e.second > COUNT || e.first.empty()) continue;
        out += COLORS[e.second - 1].key;
        out += '\t';
        out += to_utf8(e.first);
        out += "\r\n";
    }
    return out;
}

std::vector<std::pair<std::wstring, int>> parse(const std::string& text) {
    std::vector<std::pair<std::wstring, int>> out;
    size_t i = 0;
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) i = 3;
    while (i < text.size()) {
        size_t e = text.find('\n', i);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(i, e - i);
        i = e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        size_t t = line.find('\t');
        if (t == std::string::npos) continue;
        int id = from_key(line.substr(0, t));
        std::wstring path = from_utf8(line.substr(t + 1));
        if (id && !path.empty()) out.emplace_back(path, id);
    }
    return out;
}

// ---------------------------------------------------------------- labels.txt
std::wstring store_path() {
    wchar_t* dir = nullptr;
    std::wstring p;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &dir))) p = dir;
    CoTaskMemFree(dir);
    if (p.empty()) return p;
    return p + L"\\tvpthumb\\labels.txt";
}

static bool read_file(const std::wstring& path, std::string& out) {
    out.clear();
    for (int tries = 0; tries < 20; tries++) {   // 書いている最中ならすこし待つ
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            DWORD e = GetLastError();
            if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return true;
            Sleep(25);
            continue;
        }
        LARGE_INTEGER sz = {};
        GetFileSizeEx(h, &sz);
        if (sz.QuadPart > (64 << 20)) { CloseHandle(h); return false; }
        out.resize((size_t)sz.QuadPart);
        DWORD got = 0;
        BOOL ok = out.empty() || ReadFile(h, &out[0], (DWORD)out.size(), &got, nullptr);
        CloseHandle(h);
        if (!ok || got != out.size()) return false;
        return true;
    }
    return false;
}

// 読んだ物をとっておき、labels.txt の更新時刻が変わったら読み直す（サムネイルは何本も続けて来る）
static SRWLOCK g_lock = SRWLOCK_INIT;
static FILETIME g_time = {};
static ULONGLONG g_size = ~0ull;
static std::unordered_map<std::string, int> g_map;

static void refresh_cache() {
    std::wstring path = store_path();
    WIN32_FILE_ATTRIBUTE_DATA fa = {};
    FILETIME t = {};
    ULONGLONG sz = 0;
    if (!path.empty() && GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) {
        t = fa.ftLastWriteTime;
        sz = ((ULONGLONG)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
    }
    AcquireSRWLockShared(&g_lock);
    bool same = CompareFileTime(&t, &g_time) == 0 && sz == g_size;
    ReleaseSRWLockShared(&g_lock);
    if (same) return;
    std::string text;
    if (sz && !read_file(path, text)) return;
    std::unordered_map<std::string, int> m;
    for (auto& e : parse(text)) m[normalize_key(e.first)] = e.second;
    AcquireSRWLockExclusive(&g_lock);
    g_map.swap(m);
    g_time = t;
    g_size = sz;
    ReleaseSRWLockExclusive(&g_lock);
}

int get(const std::wstring& path) {
    refresh_cache();
    std::string k = normalize_key(path);
    AcquireSRWLockShared(&g_lock);
    auto it = g_map.find(k);
    int id = it == g_map.end() ? 0 : it->second;
    ReleaseSRWLockShared(&g_lock);
    return id;
}

bool set(const std::vector<std::wstring>& paths, int id) {
    std::wstring path = store_path();
    if (path.empty()) return false;
    std::wstring dir = path.substr(0, path.find_last_of(L'\\'));
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    // 書く人を 1 人にする（エクスプローラーと XYplorer で同時に付けたとき）
    std::wstring lockp = dir + L"\\labels.lock";
    HANDLE lk = INVALID_HANDLE_VALUE;
    for (int tries = 0; tries < 100 && lk == INVALID_HANDLE_VALUE; tries++) {
        lk = CreateFileW(lockp.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (lk == INVALID_HANDLE_VALUE) Sleep(20);
    }
    if (lk == INVALID_HANDLE_VALUE) return false;
    std::string text;
    bool ok = read_file(path, text);
    if (ok) {
        auto entries = parse(text);
        std::unordered_map<std::string, size_t> where;
        std::vector<std::pair<std::wstring, int>> out;
        for (auto& e : entries) {
            std::string k = normalize_key(e.first);
            auto it = where.find(k);
            if (it != where.end()) out[it->second] = e;
            else { where[k] = out.size(); out.push_back(e); }
        }
        for (auto& p : paths) {
            std::string k = normalize_key(p);
            auto it = where.find(k);
            if (it != where.end()) out[it->second].second = id;
            else if (id) { where[k] = out.size(); out.emplace_back(p, id); }
        }
        std::string data = serialize(out);
        std::wstring tmp = path + L".tmp";
        HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        ok = h != INVALID_HANDLE_VALUE;
        if (ok) {
            DWORD put = 0;
            ok = WriteFile(h, data.data(), (DWORD)data.size(), &put, nullptr) && put == data.size();
            ok = FlushFileBuffers(h) && ok;
            CloseHandle(h);
        }
        if (ok) ok = MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        if (!ok) DeleteFileW(tmp.c_str());
    }
    CloseHandle(lk);
    return ok;
}

// ---------------------------------------------------------------- 色枠
int frame_width(int maxdim) { return std::max(3, (int)(maxdim * 0.03 + 0.5)); }   // 256 で 8 px、96 で 3 px

HBITMAP add_frame(HBITMAP inner, int id, int t) {
    if (id < 1 || id > COUNT || !inner || t < 1) return inner;
    DIBSECTION ds = {};
    if (GetObjectW(inner, sizeof(ds), &ds) != sizeof(ds) || !ds.dsBm.bmBits || ds.dsBm.bmBitsPixel != 32) return inner;
    GdiFlush();
    int w = ds.dsBm.bmWidth, h = ds.dsBm.bmHeight, W = w + 2 * t, H = h + 2 * t;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP out = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!out || !bits) {
        if (out) DeleteObject(out);
        return inner;
    }
    COLORREF c = color(id).rgb;
    uint8_t px[4] = {GetBValue(c), GetGValue(c), GetRValue(c), 255};
    uint8_t* dst = (uint8_t*)bits;
    const uint8_t* src = (const uint8_t*)ds.dsBm.bmBits;
    // 入りも出も上から下の DIB（render_sheet は biHeight < 0 で作る）。GetObject の dsBmih.biHeight は
    // 上から下でも正の値を返すので、それで向きを決めない（12-15 GGear で上下が逆になった）
    for (int y = 0; y < H; y++) {
        uint8_t* row = dst + (size_t)y * W * 4;
        if (y < t || y >= H - t) {
            for (int x = 0; x < W; x++) memcpy(row + x * 4, px, 4);
            continue;
        }
        for (int x = 0; x < t; x++) {
            memcpy(row + x * 4, px, 4);
            memcpy(row + (W - 1 - x) * 4, px, 4);
        }
        int sy = y - t;
        memcpy(row + t * 4, src + (size_t)sy * ds.dsBm.bmWidthBytes, (size_t)w * 4);
    }
    DeleteObject(inner);
    return out;
}

}  // namespace label

// ---------------------------------------------------------------- 右クリックのメニュー
static const CLSID CLSID_Tp_LocalThumbnailCache = {0x50ef4544, 0xac9f, 0x4a8e, {0xb2, 0x1b, 0x8a, 0x26, 0x18, 0x0d, 0xb1, 0x3f}};
static const IID IID_Tp_ThumbnailCache = {0xf676c15d, 0x596a, 0x4ce2, {0x82, 0x34, 0x33, 0x99, 0x6f, 0x44, 0x5d, 0xb1}};
static const IID IID_Tp_ShellItem = {0x43826d1e, 0xe718, 0x42ee, {0xbc, 0x55, 0xa1, 0xe2, 0x61, 0xc3, 0x7b, 0xfe}};
static const IID IID_Tp_ShellExtInit = {0x000214e8, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const IID IID_Tp_ContextMenu = {0x000214e4, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

static bool is_tvpp(const std::wstring& p) { return lstrcmpiW(PathFindExtensionW(p.c_str()), L".tvpp") == 0; }

static bool japanese() { return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_JAPANESE; }

// 付け外しのあと、エクスプローラーのサムネイルのキャッシュを作り直して表示を更新する（.tvpp には触らない）
struct RefreshJob {
    std::vector<std::wstring> paths;
};

static DWORD WINAPI refresh_thread(void* arg) {
    RefreshJob* job = (RefreshJob*)arg;
    IThumbnailCache* tc = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_Tp_LocalThumbnailCache, nullptr, CLSCTX_INPROC_SERVER, IID_Tp_ThumbnailCache, (void**)&tc))) {
        for (auto& p : job->paths) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(p.c_str(), nullptr, IID_Tp_ShellItem, (void**)&item))) {
                for (UINT s : {96u, 256u}) {
                    ISharedBitmap* b = nullptr;
                    tc->GetThumbnail(item, s, WTS_FORCEEXTRACTION, &b, nullptr, nullptr);
                    if (b) b->Release();
                }
                item->Release();
            }
            SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, p.c_str(), nullptr);
        }
        tc->Release();
    } else {
        for (auto& p : job->paths) SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, p.c_str(), nullptr);
    }
    delete job;
    dll_release();
    return 0;
}

// メニューの色の丸（32 ビット premultiplied）
static double seg_dist(double px, double py, double ax, double ay, double bx, double by) {
    double vx = bx - ax, vy = by - ay, t = ((px - ax) * vx + (py - ay) * vy) / (vx * vx + vy * vy);
    t = std::max(0.0, std::min(1.0, t));
    double dx = px - (ax + t * vx), dy = py - (ay + t * vy);
    return dx * dx + dy * dy;
}

// 今のラベルは丸の中に白いチェック（hbmpItem があるとメニューのチェックの印が出ないため）
static HBITMAP dot_bitmap(COLORREF c, int size, bool check) {
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) return bmp;
    uint8_t* p = (uint8_t*)bits;
    double r = size * (check ? 0.46 : 0.36), cx = size / 2.0, cy = size / 2.0;
    double lw = std::max(1.2, size * 0.09), lw2 = lw * lw;
    double ax = size * 0.28, ay = size * 0.52, bx = size * 0.44, by = size * 0.67, ex = size * 0.73, ey = size * 0.35;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            // 4×4 の下見本で縁をなめらかに
            int in = 0, mark = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    double fx = x + (sx + 0.5) / 4, fy = y + (sy + 0.5) / 4, dx = fx - cx, dy = fy - cy;
                    if (dx * dx + dy * dy > r * r) continue;
                    in++;
                    if (check && (seg_dist(fx, fy, ax, ay, bx, by) <= lw2 / 4 || seg_dist(fx, fy, bx, by, ex, ey) <= lw2 / 4)) mark++;
                }
            int a = in * 255 / 16, wa = mark * 255 / 16;   // wa: 白の量（丸の中だけ）
            uint8_t* q = p + ((size_t)y * size + x) * 4;
            q[0] = (uint8_t)((GetBValue(c) * (a - wa) + 255 * wa) / 255);
            q[1] = (uint8_t)((GetGValue(c) * (a - wa) + 255 * wa) / 255);
            q[2] = (uint8_t)((GetRValue(c) * (a - wa) + 255 * wa) / 255);
            q[3] = (uint8_t)a;
        }
    return bmp;
}

class LabelMenu final : public IShellExtInit, public IContextMenu {
public:
    LabelMenu() { dll_addref(); }
    ~LabelMenu() {
        for (HBITMAP b : bmps_) DeleteObject(b);
        dll_release();
    }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_Tp_Unknown || riid == IID_Tp_ContextMenu) *ppv = static_cast<IContextMenu*>(this);
        else if (riid == IID_Tp_ShellExtInit) *ppv = static_cast<IShellExtInit*>(this);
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
    // IShellExtInit: 選んだファイルのうち .tvpp だけを持つ
    IFACEMETHODIMP Initialize(PCIDLIST_ABSOLUTE, IDataObject* data, HKEY) {
        paths_.clear();
        if (!data) return E_INVALIDARG;
        FORMATETC fe = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM sm = {};
        if (FAILED(data->GetData(&fe, &sm))) return E_INVALIDARG;
        HDROP drop = (HDROP)GlobalLock(sm.hGlobal);
        if (drop) {
            UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < n; i++) {
                UINT len = DragQueryFileW(drop, i, nullptr, 0);
                std::wstring p(len, L'\0');
                DragQueryFileW(drop, i, &p[0], len + 1);
                if (is_tvpp(p)) paths_.push_back(p);
            }
            GlobalUnlock(sm.hGlobal);
        }
        ReleaseStgMedium(&sm);
        return paths_.empty() ? E_FAIL : S_OK;
    }
    // IContextMenu: 「ラベル」の下に色 7 つと「ラベルを外す」
    IFACEMETHODIMP QueryContextMenu(HMENU menu, UINT index, UINT first, UINT last, UINT flags) {
        if ((flags & CMF_DEFAULTONLY) || paths_.empty()) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);
        if (last < first + label::COUNT + 1) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);
        bool ja = japanese();
        int cur = label::get(paths_[0]);   // 全部が同じ色のときだけチェックを入れる
        for (size_t i = 1; i < paths_.size() && cur; i++)
            if (label::get(paths_[i]) != cur) cur = 0;
        HMENU sub = CreatePopupMenu();
        if (!sub) return E_OUTOFMEMORY;
        int size = GetSystemMetrics(SM_CXMENUCHECK);
        if (size < 12) size = 16;
        for (int id = 1; id <= label::COUNT; id++) {
            const label::Color& c = label::color(id);
            HBITMAP b = dot_bitmap(c.rgb, size, id == cur);
            if (b) bmps_.push_back(b);
            MENUITEMINFOW mi = {};
            mi.cbSize = sizeof(mi);
            mi.fMask = MIIM_ID | MIIM_STRING | MIIM_STATE | MIIM_BITMAP;
            mi.wID = first + id - 1;
            mi.dwTypeData = (LPWSTR)(ja ? c.ja : c.en);
            mi.fState = id == cur ? MFS_CHECKED : MFS_UNCHECKED;
            mi.hbmpItem = b;
            InsertMenuItemW(sub, id - 1, TRUE, &mi);
        }
        AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(sub, MF_STRING, first + label::COUNT, ja ? L"ラベルを外す" : L"Remove Label");
        MENUITEMINFOW top = {};
        top.cbSize = sizeof(top);
        top.fMask = MIIM_SUBMENU | MIIM_STRING | MIIM_ID;
        top.wID = first + label::COUNT + 1;
        top.hSubMenu = sub;
        top.dwTypeData = (LPWSTR)(ja ? L"ラベル" : L"Label");
        if (!InsertMenuItemW(menu, index, TRUE, &top)) {
            DestroyMenu(sub);
            return E_FAIL;
        }
        return MAKE_HRESULT(SEVERITY_SUCCESS, 0, label::COUNT + 2);
    }
    IFACEMETHODIMP InvokeCommand(CMINVOKECOMMANDINFO* ici) {
        if (!ici) return E_INVALIDARG;
        int cmd = -1;
        if (!HIWORD(ici->lpVerb)) cmd = LOWORD(ici->lpVerb);
        else {
            std::string v = ici->lpVerb;   // 動作確認用に名前でも呼べる: tvplabel.red … tvplabel.none
            if (v == "tvplabel.none") cmd = label::COUNT;
            else if (v.rfind("tvplabel.", 0) == 0 && label::from_key(v.substr(9))) cmd = label::from_key(v.substr(9)) - 1;
        }
        if (cmd < 0 || cmd > label::COUNT) return E_FAIL;
        int id = cmd == label::COUNT ? 0 : cmd + 1;
        if (!label::set(paths_, id)) return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        RefreshJob* job = new (std::nothrow) RefreshJob{paths_};
        if (job) {
            dll_addref();
            if (!SHCreateThread(refresh_thread, job, CTF_COINIT_STA | CTF_PROCESS_REF | CTF_FREELIBANDEXIT, nullptr)) {
                delete job;
                dll_release();
            }
        }
        return S_OK;
    }
    IFACEMETHODIMP GetCommandString(UINT_PTR cmd, UINT type, UINT*, CHAR* name, UINT cch) {
        if (cmd > (UINT_PTR)label::COUNT) return E_INVALIDARG;
        std::string verb = cmd == (UINT_PTR)label::COUNT ? "tvplabel.none" : std::string("tvplabel.") + label::color((int)cmd + 1).key;
        if (type == GCS_VERBW) {
            std::wstring w(verb.begin(), verb.end());
            lstrcpynW((LPWSTR)name, w.c_str(), cch);
            return S_OK;
        }
        if (type == GCS_VERBA) {
            lstrcpynA(name, verb.c_str(), cch);
            return S_OK;
        }
        if (type == GCS_VALIDATEA || type == GCS_VALIDATEW) return S_OK;
        return E_NOTIMPL;
    }

private:
    LONG ref_ = 1;
    std::vector<std::wstring> paths_;
    std::vector<HBITMAP> bmps_;
};

HRESULT label_menu_create(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    LabelMenu* m = new (std::nothrow) LabelMenu();
    if (!m) return E_OUTOFMEMORY;
    HRESULT hr = m->QueryInterface(riid, ppv);
    m->Release();
    return hr;
}
