# tvpthumb

TVPaint 12.1 の .tvpp の中身を、Windows のエクスプローラーと XYplorer のサムネイル・プレビューに表示するシェル拡張です。

- クリップ（カット）ごとに 1 コマ目をカメラの枠で切り出して並べ、左上にクリップ名を表示します。非表示のクリップは出しません
- 表示中のレイヤーだけを白い紙に重ねます
- .tvpp には書き込みません。TVPaint の関連付け（開くアプリ・アイコン）も変えません
- 読むのは各レイヤーの 1 枚目とファイルの一部だけなので、700 MB の .tvpp でも 1 本 0.3 秒ほどで表示します

## インストール

[Releases](https://github.com/pikoponpoko/tvpthumb/releases) から zip をダウンロードして展開し、`install.bat` をダブルクリックします。管理者権限は不要で、使っている Windows ユーザーだけにインストールされます。

- アンインストール: コマンドプロンプトで `install.bat /u`
- アップデート: 新しい版の `install.bat` を実行すると、古い版は自動でアンインストールされます
- ダウンロードした zip で警告が出るときは、展開する前に zip のプロパティで「許可する」にチェックしてください
- XYplorer では Configuration | Preview | Thumbnails | Show thumbnails for non-images をオンにします

## 動作環境

- Windows 10・11（64 ビット）。32 ビットのアプリでも表示されます
- TVPaint 12.1 で作った .tvpp で動作を確認しています

## ビルド

Linux の MinGW-w64 で、64 ビットと 32 ビットの DLL を作ります（Windows では MSYS2 の MinGW でも同じ）。

```sh
sudo apt-get install g++-mingw-w64-x86-64-posix g++-mingw-w64-i686-posix libz-mingw-w64-dev
sh build.sh     # dist に DLL と動作確認用の exe
sh pack.sh .    # 配布用の zip
```

動作確認用の exe:

- `tvpthumb_test_x64.exe shell <.tvpp> <出力.png> 256` エクスプローラーと同じ経路でサムネイルを PNG に書き出す
- `tvpthumb_test_x64.exe refresh <フォルダー> 96,256` フォルダー内の .tvpp のサムネイルを作り直し、エクスプローラーのキャッシュを更新する

## 登録内容

すべて `HKCU\Software\Classes` に登録します。

- サムネイル: IThumbnailProvider `{9C5606CB-DAF2-4D14-BD87-2A3E2889D9CD}`
- プレビュー: IPreviewHandler `{03FD1E89-03A8-4A83-BB1D-51369358DCDA}`
- `.tvpp\ShellEx`、`HKCU\Software\Microsoft\Windows\CurrentVersion\PreviewHandlers`
- `.tvpp` と `SystemFileAssociations\.tvpp` に `Treatment`=0・`TypeOverlay`=""（影とアプリのアイコンを重ねない）

アンインストールでは、足した値とキーだけを削除します。

## ライセンス

MIT（[LICENSE](LICENSE)）。同梱の zlib・winpthreads のライセンスは [dist/LICENSES.txt](dist/LICENSES.txt) にあります。

TVPaint Développement の公式ツールではありません。

## English

tvpthumb is a Windows shell extension that shows thumbnails and previews of TVPaint 12.1 `.tvpp` files in File Explorer and XYplorer. The first frame of each clip is cropped to the camera frame and labeled with the clip name. Download the zip from [Releases](https://github.com/pikoponpoko/tvpthumb/releases), extract it and double-click `install.bat` (per-user, no admin rights). Uninstall with `install.bat /u`. MIT License. Not affiliated with TVPaint Développement.
