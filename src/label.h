// .tvpp のラベル（色）。ファイルの場所で覚え、%APPDATA%\tvpthumb\labels.txt に置く。
// TVPaint は保存のたびにファイルを作り直すので、ファイル本体（ADS）やファイル ID には書かない
#pragma once
#include <windows.h>

#include <string>
#include <vector>

namespace label {

constexpr int COUNT = 7;   // 1〜7。0 はラベルなし

struct Color {
    const char* key;       // labels.txt に書く名前
    COLORREF rgb;
    const wchar_t* ja;
    const wchar_t* en;
};
const Color& color(int id);   // 1〜COUNT
int from_key(const std::string& key);   // 見つからなければ 0

int get(const std::wstring& path);   // 0 ならラベルなし
// paths のラベルを id（0 で外す）にする。書けたら true
bool set(const std::vector<std::wstring>& paths, int id);

std::wstring store_path();

// 枠の太さ（maxdim 四方のサムネイルのとき）
int frame_width(int maxdim);
// 32 ビット（premultiplied）の絵のまわりに太さ t の色の枠を足した絵を返す（絵には重ねない。inner は消す）
HBITMAP add_frame(HBITMAP inner, int id, int t);

// 中身（テストのため Windows に頼らない形）
std::string normalize_key(const std::wstring& path);   // 大文字にそろえた UTF-8
std::string serialize(const std::vector<std::pair<std::wstring, int>>& entries);
std::vector<std::pair<std::wstring, int>> parse(const std::string& text);

}  // namespace label

// 右クリックのメニュー（IShellExtInit・IContextMenu）。dll.cpp のクラスファクトリーから作る
HRESULT label_menu_create(REFIID riid, void** ppv);
