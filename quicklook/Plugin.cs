// QuickLook（QL-Win）で .tvpp を再生する。カットをファイルの順に続けて流す
using QuickLook.Common.Plugin;
using System;
using System.IO;

namespace QuickLook.Plugin.TvppViewer;

public sealed class Plugin : IViewer
{
    private TvppPanel _panel;
    private IntPtr _h;
    private string _error;

    public int Priority => 0;

    public void Init()
    {
    }

    public bool CanHandle(string path)
    {
        return !Directory.Exists(path) && path.EndsWith(".tvpp", StringComparison.OrdinalIgnoreCase);
    }

    // 開いてカメラの枠の縦横比を読み、窓の大きさを決める（絵はまだ描かない）
    public void Prepare(string path, ContextObject context)
    {
        double aspect = 16.0 / 9.0;
        if (!Native.Load())
        {
            _error = "この QuickLook では再生できません（x64 版の QuickLook が必要です）。";
        }
        else
        {
            _h = Native.TvpOpen(path);
            if (_h == IntPtr.Zero)
                _error = "この .tvpp は読み込めませんでした。";
            else
            {
                double a = Native.TvpAspect(_h);
                if (a > 0.2 && a < 5)
                    aspect = a;
            }
        }
        context.SetPreferredSizeFit(TvppPanel.SizeFor(1280, aspect), 0.8);
    }

    public void View(string path, ContextObject context)
    {
        context.Title = Path.GetFileName(path);
        _panel = new TvppPanel(_h, _error, context);
        _h = IntPtr.Zero;   // ここからはパネルが閉じる
        context.ViewerContent = _panel;
        context.IsBusy = false;
    }

    public void Cleanup()
    {
        _panel?.Dispose();
        _panel = null;
        if (_h != IntPtr.Zero)
        {
            Native.TvpClose(_h);
            _h = IntPtr.Zero;
        }
    }
}
