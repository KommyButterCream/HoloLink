using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using static HoloLink.Presentation.Interop.DwmNativeMethods;

namespace HoloLink.Presentation.Interop;

public sealed class FullScreenWindow(Window window)
{
    // 창에서 한 번 변경하면 Workspace와 영상 테두리도 같은 상태를 상속한다.
    public static readonly DependencyProperty IsFullScreenProperty =
        DependencyProperty.RegisterAttached("IsFullScreen", typeof(bool), typeof(FullScreenWindow),
            new FrameworkPropertyMetadata(false, FrameworkPropertyMetadataOptions.Inherits));

    public static bool GetIsFullScreen(DependencyObject target) =>
        (bool)target.GetValue(IsFullScreenProperty);

    public static void SetIsFullScreen(DependencyObject target, bool value) =>
        target.SetValue(IsFullScreenProperty, value);

    private WindowPlacement _previous;

    public bool IsActive => GetIsFullScreen(window);

    public void Enter()
    {
        if (IsActive)
        {
            return;
        }

        var hwnd = new WindowInteropHelper(window).Handle;
        const uint nearest = 2;
        var info = new MonitorInfo { Size = Marshal.SizeOf<MonitorInfo>() };
        _previous = new WindowPlacement { Length = Marshal.SizeOf<WindowPlacement>() };
        if (!GetMonitorInfoW(MonitorFromWindow(hwnd, nearest), ref info) ||
            !GetWindowPlacement(hwnd, ref _previous))
        {
            throw new Win32Exception(Marshal.GetLastWin32Error());
        }

        // 최대화의 작업 영역 제한을 풀고 같은 모니터의 전체 픽셀 좌표를 사용한다.
        window.WindowState = WindowState.Normal;
        SetIsFullScreen(window, true);
        var bounds = info.Monitor;
        const uint keepZOrder = 0x0004;
        if (!SetWindowPos(hwnd, 0, bounds.Left, bounds.Top,
                bounds.Right - bounds.Left, bounds.Bottom - bounds.Top, keepZOrder))
        {
            var error = new Win32Exception(Marshal.GetLastWin32Error());
            Exit();
            throw error;
        }
    }

    public void Exit()
    {
        if (!IsActive)
        {
            return;
        }

        SetIsFullScreen(window, false);
        if (!SetWindowPlacement(new WindowInteropHelper(window).Handle, in _previous))
        {
            throw new Win32Exception(Marshal.GetLastWin32Error());
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct WindowPlacement
    {
        public int Length, Flags, ShowCommand;
        public int MinX, MinY, MaxX, MaxY;
        public DwmNativeMethods.Rect NormalPosition;
    }

    [DllImport("user32.dll", SetLastError = true)]
    private static extern bool GetWindowPlacement(nint hwnd, ref WindowPlacement placement);

    [DllImport("user32.dll", SetLastError = true)]
    private static extern bool SetWindowPlacement(nint hwnd, in WindowPlacement placement);

    [DllImport("user32.dll", SetLastError = true)]
    private static extern bool SetWindowPos(nint hwnd, nint insertAfter, int x, int y, int width, int height, uint flags);
}
