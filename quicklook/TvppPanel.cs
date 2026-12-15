// 再生の画面: 絵（左上にカット名）と、その下のカットごとに区切ったバー。
// 絵のクリックで一時停止と再生、ホイールで 1 コマずつ、バーのクリック・ドラッグで移動
// （スペースと矢印のキーは QuickLook が使うので使わない）
using QuickLook.Common.Plugin;
using System;
using System.Diagnostics;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

namespace QuickLook.Plugin.TvppViewer;

public sealed class TvppPanel : Grid, IDisposable
{
    private const double Edge = 8, BarGap = 6, BarHit = 10;

    // 幅 w（DIP）の絵を出すのに要る大きさ
    public static Size SizeFor(double w, double aspect)
    {
        return new Size(w + 2 * Edge, Math.Round(w / aspect) + 2 * Edge + BarGap + BarHit);
    }

    private struct Cut
    {
        public int Start, Frames, W, H;
        public string Name;
    }

    private readonly ContextObject _context;
    private IntPtr _h;
    private readonly Grid _group = new();
    private readonly Grid _stage = new();
    private readonly Image _image = new();
    private readonly Border _label = new();
    private readonly TextBlock _labelText = new();
    private readonly CutBar _bar = new();
    private readonly DispatcherTimer _sizeTimer;
    private WriteableBitmap _bmp, _next;
    private Cut[] _cuts = [];
    private int _count;
    private double _fps = 24;
    private int _cur, _want = -1, _g0;
    private bool _waited, _playing = true, _seeking, _rendering;
    private int _wheel;
    private readonly Stopwatch _clock = Stopwatch.StartNew();
    private long _t0;
    private int _boxW, _boxH;

    // h は Plugin.Prepare で開いたもの（閉じるのはこちら）。開けなかったときは error を出す
    public TvppPanel(IntPtr h, string error, ContextObject context)
    {
        _context = context;
        Background = Brushes.Transparent;
        Focusable = false;

        if (h == IntPtr.Zero)
        {
            ShowMessage(error ?? "この .tvpp は読み込めませんでした。");
            return;
        }
        _h = h;
        _count = Native.TvpCount(_h);
        _fps = Native.TvpFps(_h);
        if (!(_fps >= 1 && _fps <= 240))
            _fps = 24;
        Native.TvpSetBudget(_h, 768, 256);
        ReadCuts();

        // 絵とカット名
        RenderOptions.SetBitmapScalingMode(_image, BitmapScalingMode.HighQuality);
        _image.Stretch = Stretch.Fill;
        _stage.Children.Add(_image);
        _labelText.Foreground = Brushes.White;
        _labelText.FontFamily = new FontFamily("Yu Gothic UI");
        _labelText.FontWeight = FontWeights.SemiBold;
        _label.Background = Brushes.Black;
        _label.Child = _labelText;
        _label.HorizontalAlignment = HorizontalAlignment.Left;
        _label.VerticalAlignment = VerticalAlignment.Top;
        _label.IsHitTestVisible = false;
        _stage.Children.Add(_label);
        _stage.Cursor = Cursors.Arrow;
        _stage.MouseLeftButtonDown += (_, e) =>
        {
            SetPlaying(!_playing);
            e.Handled = true;
        };

        // バー
        _bar.Height = BarGap + BarHit;
        _bar.Dark = context.Theme == Themes.Dark;
        _bar.Seek += OnSeek;

        _group.HorizontalAlignment = HorizontalAlignment.Center;
        _group.VerticalAlignment = VerticalAlignment.Center;
        _group.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        _group.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        Grid.SetRow(_stage, 0);
        Grid.SetRow(_bar, 1);
        _group.Children.Add(_stage);
        _group.Children.Add(_bar);
        Children.Add(_group);

        _sizeTimer = new DispatcherTimer(DispatcherPriority.Background) { Interval = TimeSpan.FromMilliseconds(200) };
        _sizeTimer.Tick += (_, _) =>
        {
            _sizeTimer.Stop();
            ApplySize();
        };
        MouseWheel += (_, e) =>
        {
            _wheel += e.Delta;
            int steps = _wheel / Mouse.MouseWheelDeltaForOneLine;
            if (steps != 0)
            {
                _wheel -= steps * Mouse.MouseWheelDeltaForOneLine;
                Step(-steps);   // 手前に回すと次のコマ
            }
            e.Handled = true;
        };
        Loaded += (_, _) =>
        {
            ApplySize();
            if (!_rendering)
            {
                CompositionTarget.Rendering += OnRendering;
                _rendering = true;
            }
        };
        SizeChanged += (_, _) =>
        {
            if (_boxW == 0)
                return;
            LayoutStage();
            _sizeTimer.Stop();
            _sizeTimer.Start();
        };
    }

    private void ShowMessage(string text)
    {
        Children.Add(new TextBlock
        {
            Text = text,
            Foreground = _context.Theme == Themes.Dark ? Brushes.White : Brushes.Black,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            TextWrapping = TextWrapping.Wrap,
            Margin = new Thickness(16),
        });
    }

    private void ReadCuts()
    {
        int n = Native.TvpCutCount(_h);
        var cuts = new Cut[n];
        var name = new StringBuilder(256);
        for (int i = 0; i < n; i++)
        {
            Native.TvpCut(_h, i, out cuts[i].Start, out cuts[i].Frames, out cuts[i].W, out cuts[i].H, name, name.Capacity);
            cuts[i].Name = name.ToString();
        }
        _cuts = cuts;
        _bar.SetCuts(Array.ConvertAll(cuts, c => c.Frames), _count);
    }

    private double Scale => VisualTreeHelper.GetDpi(this).DpiScaleX;

    // 窓の大きさから絵の大きさを決め、描き直してもらう
    private void ApplySize()
    {
        if (_h == IntPtr.Zero)
            return;
        double s = Scale;
        int w = (int)Math.Round((ActualWidth - 2 * Edge) * s);
        int h = (int)Math.Round((ActualHeight - 2 * Edge - BarGap - BarHit) * s);
        if (w < 16 || h < 16)
            return;
        if (Math.Abs(w - _boxW) <= 2 && Math.Abs(h - _boxH) <= 2)
            return;
        bool first = _boxW == 0;
        _boxW = w;
        _boxH = h;
        Native.TvpSetSize(_h, w, h);
        ReadCuts();
        if (first)
        {
            // 1 コマ目は待って出す
            if (TryShow(0, true))
                Anchor();
        }
        else
        {
            _want = _cur;
            _waited = true;
            Native.TvpPlayFrom(_h, _cur);
        }
        LayoutStage();
    }

    // 絵の置き場所の大きさ（DIP）: いまのカットの縦横比を窓に収める
    private void LayoutStage()
    {
        if (_cuts.Length == 0)
            return;
        int ci = Math.Max(0, Native.TvpCutOf(_h, _cur));
        double a = _cuts[ci].H > 0 ? (double)_cuts[ci].W / _cuts[ci].H : Native.TvpAspect(_h);
        if (_bmp != null && _bmp.PixelHeight > 0)
            a = (double)_bmp.PixelWidth / _bmp.PixelHeight;
        double aw = Math.Max(1, ActualWidth - 2 * Edge), ah = Math.Max(1, ActualHeight - 2 * Edge - BarGap - BarHit);
        double w = aw, h = aw / a;
        if (h > ah)
        {
            h = ah;
            w = ah * a;
        }
        // 描いた絵の画素にそろえる（ぼけないように）
        double s = Scale;
        if (_bmp != null && Math.Abs(_bmp.PixelWidth / s - w) < 3 && Math.Abs(_bmp.PixelHeight / s - h) < 3)
        {
            w = _bmp.PixelWidth / s;
            h = _bmp.PixelHeight / s;
        }
        _stage.Width = w;
        _stage.Height = h;
        _bar.Width = w;
        double px = Math.Max(12, Math.Min(20, Math.Round(h * 0.045)));
        _labelText.FontSize = px;
        _label.Padding = new Thickness(Math.Max(3, px / 3), Math.Max(1, px / 8), Math.Max(3, px / 3), Math.Max(1, px / 8));
    }

    private void Anchor()
    {
        _t0 = _clock.ElapsedTicks;
        _g0 = _cur;
    }

    private void SetPlaying(bool on)
    {
        _playing = on;
        if (on)
            Anchor();
    }

    // 一時停止して d コマ動かす（まだ出ていないコマを待っているときは、そのコマから数える）
    private void Step(int d)
    {
        if (_count <= 0)
            return;
        SetPlaying(false);
        int g = ((_want >= 0 ? _want : _cur) + d) % _count;
        if (g < 0)
            g += _count;
        _want = g;
        _waited = true;
        Native.TvpPlayFrom(_h, g);
    }

    private void OnSeek(double u, bool done)
    {
        if (_count <= 0)
            return;
        _seeking = !done;
        int g = (int)Math.Floor(Math.Min(Math.Max(u, 0), 0.999999) * _count);
        if (g != _cur)
        {
            _want = g;
            _waited = true;
            Native.TvpPlayFrom(_h, g);
        }
        if (done)
            Anchor();
    }

    // g のコマを出せたら true（大きさの違う絵になるときは、描けてから差し替える）
    private bool TryShow(int g, bool wait)
    {
        int ci = Native.TvpCutOf(_h, g);
        if (ci < 0)
            return false;
        int w = _cuts[ci].W, h = _cuts[ci].H;
        if (w <= 0 || h <= 0)
            return false;
        WriteableBitmap target;
        if (_bmp != null && _bmp.PixelWidth == w && _bmp.PixelHeight == h)
            target = _bmp;
        else
        {
            if (_next == null || _next.PixelWidth != w || _next.PixelHeight != h)
            {
                double dpi = 96 * Scale;
                _next = new WriteableBitmap(w, h, dpi, dpi, PixelFormats.Bgr32, null);
            }
            target = _next;
        }
        target.Lock();
        int r = Native.TvpFrame(_h, g, wait ? 1 : 0, target.BackBuffer, target.BackBufferStride, w, h, out int ow, out int oh);
        if (r == 1)
            target.AddDirtyRect(new Int32Rect(0, 0, ow, oh));
        target.Unlock();
        if (r == -1)
        {
            // 大きさを変えた直後など。描き直しを待つ
            ReadCuts();
            return false;
        }
        if (r != 1)
            return false;
        if (target != _bmp)
        {
            _bmp = target;
            _next = null;
            _image.Source = _bmp;
        }
        _cur = g;
        _labelText.Text = _cuts[ci].Name;
        _bar.Current = g;
        LayoutStage();
        Native.TvpPlayFrom(_h, g);
        return true;
    }

    private void OnRendering(object sender, EventArgs e)
    {
        if (_h == IntPtr.Zero || _boxW == 0 || _count <= 0)
            return;
        if (_want < 0 && _playing && !_seeking)
        {
            double el = (_clock.ElapsedTicks - _t0) / (double)Stopwatch.Frequency;
            long t = _g0 + (long)Math.Floor(el * _fps);
            if (t >= _count)
            {
                _g0 -= (int)(_count * (t / _count));
                t %= _count;
            }
            if (t != _cur)
            {
                _want = (int)t;
                _waited = false;
            }
        }
        if (_want < 0)
            return;
        if (!TryShow(_want, false))
        {
            _waited = true;   // 描けたらそこから続ける
            Native.TvpPlayFrom(_h, _want);
            return;
        }
        _want = -1;
        if (_waited || !_playing)
            Anchor();
        _waited = false;
    }

    public void Dispose()
    {
        if (_rendering)
        {
            CompositionTarget.Rendering -= OnRendering;
            _rendering = false;
        }
        _sizeTimer?.Stop();
        if (_h != IntPtr.Zero)
        {
            Native.TvpClose(_h);
            _h = IntPtr.Zero;
        }
    }
}

// カットごとに区切ったバー。見せたところまで濃く塗る
internal sealed class CutBar : FrameworkElement
{
    private const double Gap = 6, H = 4, SegGap = 2;
    private int[] _frames = [];
    private int _count, _cur;

    public bool Dark { get; set; }

    public event Action<double, bool> Seek;

    public int Current
    {
        get => _cur;
        set
        {
            if (_cur == value)
                return;
            _cur = value;
            InvalidateVisual();
        }
    }

    public CutBar()
    {
        Cursor = Cursors.Arrow;
    }

    public void SetCuts(int[] frames, int count)
    {
        _frames = frames;
        _count = count;
        InvalidateVisual();
    }

    protected override void OnRender(DrawingContext dc)
    {
        double w = ActualWidth;
        dc.DrawRectangle(Brushes.Transparent, null, new Rect(0, 0, w, ActualHeight));   // クリックを受ける
        if (_count <= 0 || w <= 0)
            return;
        var fg = Dark ? Brushes.White : Brushes.Black;
        var track = new SolidColorBrush(Dark ? Color.FromArgb(51, 255, 255, 255) : Color.FromArgb(51, 0, 0, 0));
        double at = (_cur + 1) * w / _count;
        int start = 0;
        for (int i = 0; i < _frames.Length; i++)
        {
            double l = start * w / _count, r = (start + _frames[i]) * w / _count;
            if (i + 1 < _frames.Length && r - l > SegGap * 2)
                r -= SegGap;
            if (Math.Min(r, at) > l)
                dc.DrawRectangle(fg, null, new Rect(l, Gap, Math.Min(r, at) - l, H));
            if (r > Math.Max(l, at))
                dc.DrawRectangle(track, null, new Rect(Math.Max(l, at), Gap, r - Math.Max(l, at), H));
            start += _frames[i];
        }
    }

    protected override void OnMouseLeftButtonDown(MouseButtonEventArgs e)
    {
        CaptureMouse();
        Seek?.Invoke(e.GetPosition(this).X / Math.Max(1, ActualWidth), false);
        e.Handled = true;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        if (IsMouseCaptured)
            Seek?.Invoke(e.GetPosition(this).X / Math.Max(1, ActualWidth), false);
    }

    protected override void OnMouseLeftButtonUp(MouseButtonEventArgs e)
    {
        if (!IsMouseCaptured)
            return;
        ReleaseMouseCapture();
        Seek?.Invoke(e.GetPosition(this).X / Math.Max(1, ActualWidth), true);
        e.Handled = true;
    }
}
