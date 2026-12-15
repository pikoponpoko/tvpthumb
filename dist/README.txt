tvpthumb 1.0.1

TVPaint 12.1 の .tvpp の中身（カットごとの 1 コマ目とカット名）を、エクスプローラーと XYplorer のサムネイル・プレビューに表示します。

■ インストール
install.bat をダブルクリックします。管理者権限は不要で、使っている Windows ユーザーだけにインストールされます。
DLL は %LOCALAPPDATA%\tvpthumb にコピーされるので、インストール後はこのフォルダーを削除してかまいません。
ダウンロードした zip で警告が出るときは、展開する前に zip のプロパティで「許可する」にチェックしてください。

■ アンインストール
コマンドプロンプトで install.bat /u を実行します。

■ アップデート
新しい版の install.bat を実行すると、古い版は自動でアンインストールされます。
古いサムネイルが残るときは、ディスク クリーンアップで「縮小表示」を削除してください。

■ メモ
・.tvpp には書き込みません。TVPaint の関連付け（開くアプリ・アイコン）も変えません
・.tvpp を保存し直すと、サムネイルも更新されます
・エクスプローラーのプレビューは Alt+P で表示を切り替えます
・XYplorer では Configuration | Preview | Thumbnails | Show thumbnails for non-images をオンにします
・Windows 10・11（64 ビット）用です。32 ビットのアプリでも表示されます
・TVPaint 12.1 で作った .tvpp で動作を確認しています
・TVPaint Développement の公式ツールではありません
・MIT ライセンスです。同梱ライブラリーのものも含め、LICENSES.txt にあります
