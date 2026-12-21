using System.Runtime.InteropServices;

namespace HoloLink.Presentation.Interop;

internal static class DwmNativeMethods
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct NativePlacement
    {
        public int Length, Flags, ShowCommand;
        public int MinX, MinY, MaxX, MaxY;
        public DwmNativeMethods.Rect NormalPosition;
    }

    [DllImport("user32.dll", SetLastError = true)]
    internal static extern bool GetWindowPlacement(nint hwnd, ref NativePlacement placement);

    [DllImport("user32.dll", SetLastError = true)]
    internal static extern bool SetWindowPlacement(nint hwnd, in NativePlacement placement);

    [DllImport("user32.dll", SetLastError = true)]
    internal static extern bool SetWindowPos(
        nint hwnd,
        nint insertAfter,
        int x,
        int y,
        int width,
        int height,
        uint flags);

    [DllImport("user32.dll")]
    internal static extern nint MonitorFromRect(in Rect rect, uint flags);

    [DllImport("shcore.dll")]
    internal static extern int GetDpiForMonitor(nint monitor, int type, out uint x, out uint y);

    internal enum WindowAttribute
    {
        UseImmersiveDarkMode = 20,
        WindowCornerPreference = 33,
        BorderColor = 34,
        SystemBackdropType = 38
    }

    internal const int RoundWindowCorners = 2;
    internal const int NoBorderColor = -2;
    internal const int MainWindowBackdrop = 2;

    [DllImport("dwmapi.dll", ExactSpelling = true)]
    internal static extern int DwmSetWindowAttribute(
        nint hwnd,
        WindowAttribute attribute,
        in int value,
        int size);

    [StructLayout(LayoutKind.Sequential)]
    internal struct Rect
    {
        internal int Left, Top, Right, Bottom;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct MonitorInfo
    {
        internal int Size;
        internal Rect Monitor;
        internal Rect Work;
        internal uint Flags;
    }

    [DllImport("user32.dll")]
    internal static extern nint MonitorFromWindow(nint hwnd, uint flags);

    [DllImport("user32.dll", ExactSpelling = true, SetLastError = true)]
    internal static extern bool GetMonitorInfoW(nint monitor, ref MonitorInfo info);

    [DllImport("user32.dll")]
    internal static extern bool GetWindowRect(nint hwnd, out Rect rect);
}
