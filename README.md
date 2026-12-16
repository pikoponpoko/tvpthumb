# TVPthumb

TVPaint 12.1 の .tvpp の中身を、Windows のエクスプローラーと XYplorer のサムネイル・プレビューに表示するシェル拡張です。プレビューと QuickLook では、カットをファイルの順に再生します。

- サムネイル: クリップ（カット）ごとに 1 コマ目をカメラの枠で切り出して並べ、左上にクリップ名を表示します。非表示のクリップは表示しません
- 表示中のレイヤーだけを白い紙に重ねます
- .tvpp には書き込みません。プレビュー再生中もファイルハンドルを保持しないため、TVPaint の上書き保存を妨げません。TVPaint の関連付け（開くアプリ・アイコン）も変えません
- サムネイルで読むのは各レイヤーの 1 枚目とファイルの一部だけなので、700 MB の .tvpp でも 1 本 0.3 秒ほどで表示します

## 再生

エクスプローラーのプレビューウィンドウで .tvpp を選ぶと、表示中のクリップをファイルの順に続けて再生します。最後まで再生すると先頭に戻ります。

- 絵の左上にカット名、下にカットごとに区切ったシークバーを表示します
- 絵のクリックまたは Space キーで一時停止と再生を切り替え、← → キーまたはマウスホイールで 1 コマずつ移動します。Home キーで先頭に戻ります
- シークバーをクリック・ドラッグすると、その位置へ移動します
- カメラの動き（キーの間は等速）、レイヤーの不透明度と表示・非表示、Pre/Post Behavior（Hold・Repeat・Ping-Pong）を反映します。ブレンドモードとエフェクトは反映せず、音声も再生しません
- 先のコマを複数のスレッドで描きながら再生し、同じ絵になるコマは 1 回だけ描きます

[QuickLook](https://github.com/QL-Win/QuickLook)（QL-Win）用のプラグインも同梱しています。.tvpp を選んで Space キーを押すと、同じように再生します。QuickLook では Space キーと矢印キーを QuickLook が使うため、一時停止は絵のクリック、コマ送りはマウスホイールで操作します。

## ラベル

.tvpp を右クリックし、［ラベル］から色を選ぶと、サムネイルのまわりにその色の枠を表示します。

- 7 色（赤・オレンジ・黄・緑・青・紫・グレー）から選べます。複数のファイルをまとめて選択しても付けられます
- 外すときは［ラベル］>［ラベルを外す］を選びます
- Windows 11 のエクスプローラーでは［その他のオプションを確認］（Shift+F10）の中に表示されます。XYplorer では右クリックメニューに表示されます
- ラベルはファイルパスで記録します（`%APPDATA%\tvpthumb\labels.txt`）。TVPaint で上書き保存しても残りますが、名前の変更や移動をすると外れます
- 枠は中アイコン以上の表示で表示されます。詳細表示・一覧表示には表示されません
- XYplorer はサムネイルを独自にキャッシュするため、付け外しを反映するには［View］>［Caches］>［Refresh Thumbnails］（Ctrl+Alt+F5）を実行してください

## インストール

[Releases](https://github.com/pikoponpoko/tvpthumb/releases) から zip をダウンロードして展開し、`install.bat` をダブルクリックします。管理者権限は不要で、使っている Windows ユーザーだけにインストールされます。

- アンインストール: コマンドプロンプトで `install.bat /u`。QuickLook のプラグインは、QuickLook を終了してから `%APPDATA%\pooi.moe\QuickLook\QuickLook.Plugin\QuickLook.Plugin.TvppViewer` フォルダーを削除します
- アップデート: 新しいバージョンの `install.bat` を実行すると、旧バージョンは自動でアンインストールされます
- QuickLook のプラグイン: QuickLook を起動した状態で、エクスプローラーで `QuickLook.Plugin.TvppViewer.qlplugin` を選んで Space キーを押し、[Install] をクリックします。QuickLook を再起動すると有効になります（64 ビット版の QuickLook が必要です）
- ダウンロードした zip でセキュリティ警告が表示される場合は、展開する前に zip のプロパティで「許可する」にチェックしてください
- XYplorer では Configuration | Preview | Thumbnails | Show thumbnails for non-images をオンにします

## 動作環境

- Windows 10・11（64 ビット）。32 ビットのアプリでも表示されます
- TVPaint 12.1 で作った .tvpp で動作を確認しています

## ビルド

Linux の MinGW-w64 で、64 ビットと 32 ビットの DLL を作ります（Windows では MSYS2 の MinGW でも同じ）。QuickLook のプラグイン（.NET Framework 4.6.2、[QuickLook.Common](https://www.nuget.org/packages/QuickLook.Common)）は .NET SDK 8 以降で作ります。

```sh
sudo apt-get install g++-mingw-w64-x86-64-posix g++-mingw-w64-i686-posix libz-mingw-w64-dev dotnet-sdk-8.0
sh build.sh     # dist に DLL・QuickLook のプラグイン・動作確認用の exe
sh pack.sh .    # 配布用の zip（.qlplugin も作ります）
```

動作確認用の exe:

- `tvpthumb_test_x64.exe shell <.tvpp> <出力.png> 256` エクスプローラーと同じ経路でサムネイルを PNG に書き出す
- `tvpthumb_test_x64.exe refresh <フォルダー> 96,256` フォルダー内の .tvpp のサムネイルを作り直し、エクスプローラーのキャッシュを更新する
- `tvpthumb_test_x64.exe menu <DLL> <red|…|gray|none|list> <.tvpp>…` ラベルのメニューを登録せずに呼び出す
- `tvpthumb_test_x64.exe play <DLL> <.tvpp> <出力> [幅 高さ] [file|proxy|local|path|item|auto|host]` プレビューウィンドウで再生・一時停止・コマ送り・シーク・サイズ変更を試し、ファイルの読み込み方を表示する
  - `file`（既定）: `SHCreateStreamOnFileEx` の IStream を渡す
  - `proxy`: ファイル名だけを返す IStream を別のスレッドから渡す（プロキシ）
  - `local`: ファイル名だけを返す IStream を同じスレッドで渡す（プレビューウィンドウのスレッドで読む形になる）
  - `path`・`item`: `IInitializeWithFile`・`IInitializeWithItem` でパスを渡す
  - `auto`: シェルと同じく、使える初期化方法を IInitializeWithStream → IInitializeWithItem → IInitializeWithFile の順に選ぶ
  - `host`: インストール済みのハンドラーをエクスプローラーと同じ prevhost.exe で起動し、`auto` で渡す（DLL の指定は使わず、prevhost.exe が読み込んだ DLL のパスを表示する）
- `tvpthumb_test_x64.exe probe [秒 [HWND]]` 表示中のプレビューウィンドウ（HWND を指定したときはそのウィンドウ内のみ）を探し、表示中のコマ・再生中かどうか・読み込み方・読み込まれている DLL を表示する
- `tvpthumb_test_x64.exe capi <DLL> <.tvpp> <出力.raw> <幅> <高さ>` QuickLook のプラグインが使う関数で全コマを書き出す
- `tvpthumb_test_x64.exe cycle <DLL> <.tvpp> [回数]` プレビューの表示と終了を繰り返す
- `test/check.ps1 -Tvpp <.tvpp> [-Work <フォルダー>] [-Install] [-QuickLook]` 上の確認を配布用の zip でまとめて実行し、結果を `check_log.txt` に書き出す（`-Install` はインストールして prevhost.exe での再生・エクスプローラーのプレビューウィンドウ・サムネイルも、`-QuickLook` は QuickLook のプラグインも確認する）

## 登録内容

すべて `HKCU\Software\Classes` に登録します。

- サムネイル: IThumbnailProvider `{9C5606CB-DAF2-4D14-BD87-2A3E2889D9CD}`（ラベルをファイルの場所で引くため IInitializeWithItem で初期化し、`DisableProcessIsolation`=1）
- プレビュー: IPreviewHandler `{03FD1E89-03A8-4A83-BB1D-51369358DCDA}`（prevhost.exe では IInitializeWithStream を出さず、シェルから受け取ったパスでファイルを直接読む。ほかのホストで IStream を受け取ったときは、プロキシなら別のスレッドから、それ以外はプレビューウィンドウのスレッドで読む）
- ラベルのメニュー: IContextMenu `{76923FD5-51FD-4EFF-807B-473EDB6D5936}`（`SystemFileAssociations\.tvpp\ShellEx\ContextMenuHandlers\TVPthumbLabel`）
- `.tvpp\ShellEx`、`HKCU\Software\Microsoft\Windows\CurrentVersion\PreviewHandlers`
- `.tvpp` と `SystemFileAssociations\.tvpp` に `Treatment`=0・`TypeOverlay`=""（影とアプリのアイコンを重ねない）

アンインストールでは、追加した値とキーのみを削除します。ラベルの記録（`%APPDATA%\tvpthumb\labels.txt`）は残ります。

## ライセンス

MIT（[LICENSE](LICENSE)）。同梱の zlib・winpthreads のライセンスは [dist/LICENSES.txt](dist/LICENSES.txt) にあります。

TVPaint Développement の公式ツールではありません。

## English

TVPthumb is a Windows shell extension that shows thumbnails and previews of TVPaint 12.1 `.tvpp` files in File Explorer and XYplorer. The first frame of each clip is cropped to the camera frame and labeled with the clip name. The preview pane plays the visible clips in file order, with the camera moves; click the picture or press Space to pause, and use the arrow keys or the mouse wheel to step one frame at a time. A plugin for [QuickLook](https://github.com/QL-Win/QuickLook) is included (install it by previewing the `.qlplugin` file in QuickLook). Right-click a `.tvpp` file and choose **Label** to mark it with one of seven colors; the color appears as a border around the thumbnail. Labels are stored by file path in `%APPDATA%\tvpthumb\labels.txt`, so they persist when TVPaint saves the file but are removed when it is renamed or moved. Download the zip from [Releases](https://github.com/pikoponpoko/tvpthumb/releases), extract it and double-click `install.bat` (per-user, no admin rights). Uninstall with `install.bat /u`. MIT License. Not affiliated with TVPaint Développement.
