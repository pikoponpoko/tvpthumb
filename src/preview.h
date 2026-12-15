// エクスプローラーのプレビューウィンドウ（IPreviewHandler）。カットをファイルの順に続けて再生する
#pragma once
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <propsys.h>
#include <ocidl.h>

#include <memory>
#include <string>
#include <vector>

#include "play.h"

extern HINSTANCE g_inst;
extern LONG g_refs;

// 並べた絵（dll.cpp）。再生できないファイルのときに出す
HBITMAP render_sheet(IStream* stream, int maxw, int maxh, int* ow, int* oh);

// 動作確認用: プレビューの窓に送ると、出しているコマを返す。再生中は 0x40000000 を足し、
// 読み方を (1 = ファイルを直接、2 = IStream を読む専用のスレッドで) << 28 で足す。再生していなければ -1
#define WM_TVPTHUMB_STATE (WM_APP + 0x54)

void preview_attach(HINSTANCE inst);   // DllMain から（窓のクラスの登録）
void preview_detach(HINSTANCE inst);

class PreviewHandler final : public IPreviewHandler, public IPreviewHandlerVisuals, public IInitializeWithStream, public IObjectWithSite, public IOleWindow {
public:
    PreviewHandler();
    ~PreviewHandler();
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv);
    IFACEMETHODIMP_(ULONG) AddRef();
    IFACEMETHODIMP_(ULONG) Release();
    // IInitializeWithStream
    IFACEMETHODIMP Initialize(IStream* s, DWORD);
    // IObjectWithSite
    IFACEMETHODIMP SetSite(IUnknown* site);
    IFACEMETHODIMP GetSite(REFIID riid, void** ppv);
    // IOleWindow
    IFACEMETHODIMP GetWindow(HWND* phwnd);
    IFACEMETHODIMP ContextSensitiveHelp(BOOL) { return E_NOTIMPL; }
    // IPreviewHandlerVisuals
    IFACEMETHODIMP SetBackgroundColor(COLORREF c);
    IFACEMETHODIMP SetFont(const LOGFONTW*) { return S_OK; }
    IFACEMETHODIMP SetTextColor(COLORREF) { return S_OK; }
    // IPreviewHandler
    IFACEMETHODIMP SetWindow(HWND hwnd, const RECT* prc);
    IFACEMETHODIMP SetRect(const RECT* prc);
    IFACEMETHODIMP DoPreview();
    IFACEMETHODIMP Unload();
    IFACEMETHODIMP SetFocus();
    IFACEMETHODIMP QueryFocus(HWND* phwnd);
    IFACEMETHODIMP TranslateAccelerator(MSG* pmsg);

    static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM wp, LPARAM lp);

private:
    LRESULT Message(UINT m, WPARAM wp, LPARAM lp);
    void Resize();
    void Layout();                 // 絵とバーの位置（窓の大きさから）
    bool StartPlayer();
    void SizePlayer();             // 絵の大きさを窓に合わせる
    void Tick();
    void Show(int g);              // g のコマを出す（描けていなければ待つ）
    void Seek(int x);              // バーの x の位置へ
    void Step(int d);              // 一時停止して d コマ動かす
    void SetPlaying(bool on);
    void Paint(HDC dc);
    void Anchor();                 // いまの時刻を cur_ の時刻にする

    LONG ref_ = 1;
    IStream* stream_ = nullptr;
    IUnknown* site_ = nullptr;
    HWND parent_ = nullptr, hwnd_ = nullptr;
    RECT rc_ = {};
    COLORREF bg_ = RGB(255, 255, 255);

    // 再生
    std::unique_ptr<tvpp::Player> player_;
    std::shared_ptr<const tvpp::Frame> frame_;
    int cur_ = 0;
    int want_ = -1;                // 出したいコマ（描けたら出す）
    bool waited_ = false;          // want_ を待った（出したらそこから時間を数え直す）
    bool playing_ = true;
    bool seeking_ = false;
    int wheel_ = 0;                // ホイールの回した量の端数
    int kind_ = 0;                 // 読み方（WM_TVPTHUMB_STATE）
    LARGE_INTEGER t0_ = {}, freq_ = {};
    int g0_ = 0;
    int boxw_ = 0, boxh_ = 0;      // 絵を置く枠（窓の大きさから）
    RECT pic_ = {}, bar_ = {};     // 絵とバーの位置
    // 再生できないファイルは並べた絵を出す
    HBITMAP sheet_ = nullptr;
    int sw_ = 0, sh_ = 0;
};
