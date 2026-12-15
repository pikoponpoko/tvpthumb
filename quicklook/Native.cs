// tvpthumb_x64.dll（TVPthumb のシェル拡張と同じ DLL）の再生の関数
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

namespace QuickLook.Plugin.TvppViewer;

internal static class Native
{
    private const string Dll = "tvpthumb_x64.dll";

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr LoadLibraryW(string path);

    private static bool _loaded;

    // プラグインのフォルダーの DLL を先に読む（DllImport は QuickLook.exe のフォルダーを探すため）。
    // ARM64 の QuickLook では x64 の DLL が読めないので false
    public static bool Load()
    {
        if (_loaded)
            return true;
        if (!Environment.Is64BitProcess)
            return false;
        var dir = Path.GetDirectoryName(typeof(Native).Assembly.Location) ?? string.Empty;
        _loaded = LoadLibraryW(Path.Combine(dir, Dll)) != IntPtr.Zero;
        return _loaded;
    }

    [DllImport(Dll, CallingConvention = CallingConvention.StdCall, CharSet = CharSet.Unicode)]
    public static extern IntPtr TvpOpen(string path);

    [DllImport(Dll, CallingConvention = CallingConvention.StdCall)]
    public static extern void TvpClose(IntPtr h);

    [DllImport(Dll, CallingConvention = CallingConvention.StdCall)]
    public static extern int TvpCount(IntPtr h);

    [DllImport(Dll, CallingConvention = CallingConvention.StdCall)]
    public static extern double TvpFps(IntPtr h);

    [DllImport(Dll, CallingConvention = CallingConvention.StdCall)]
    public static extern double TvpAspect(IntPtr h);

    [DllImport(Dll, CallingConvention = CallingConvention.StdCall)]
    public static extern int TvpCutCount(IntPtr h);

    [DllImport(Dll, CallingConvention = CallingConvention.StdCall)]
    public static extern int TvpCutOf(IntPtr h, int g);

    [DllImport(Dll, CallingConvention = CallingConvention.StdCall, CharSet = CharSet.Unicode)]
    public static extern int TvpCut(IntPtr h, int i, out int start, out int frames, out int w, out int hh, StringBuilder name, int cap);

    [DllImport(Dll, CallingConvention = CallingConvention.StdCall)]
    public static extern void TvpSetSize(IntPtr h, int w, int hh);

    [DllImport(Dll, CallingConvention = CallingConvention.StdCall)]
    public static extern void TvpSetBudget(IntPtr h, int framesMb, int layersMb);

    [DllImport(Dll, CallingConvention = CallingConvention.StdCall)]
    public static extern void TvpPlayFrom(IntPtr h, int g);

    [DllImport(Dll, CallingConvention = CallingConvention.StdCall)]
    public static extern int TvpFrame(IntPtr h, int g, int wait, IntPtr dst, int stride, int maxw, int maxh, out int ow, out int oh);
}
