using System.Runtime.InteropServices;
using System.Text.Json;
using System.Windows;
using System.Windows.Interop;
using HoloLink.Presentation.Interop;
using static HoloLink.Presentation.Interop.DwmNativeMethods;

namespace HoloLink.Presentation.Settings;

// 위치는 가상 데스크톱 픽셀, 크기는 모니터 배율이 바뀌어도 유지할 DIP로 저장한다.
public sealed record WindowPlacement(int Left, int Top, int Width, int Height, bool Maximized)
{
    internal static WindowPlacement? Read(JsonElement item)
    {
        if (item.Number("left") is not int x || item.Number("top") is not int y ||
            item.Number("width") is not int w || item.Number("height") is not int h ||
            Math.Abs((long)x) > 1000000 || Math.Abs((long)y) > 1000000 ||
            w is <= 0 or > 65535 || h is <= 0 or > 65535)
        {
            return null;
        }

        return new(x, y, w, h, item.Flag("maximized", false));
    }

    private static double Scale(nint monitor) =>
        GetDpiForMonitor(monitor, 0, out uint dpi, out _) >= 0 && dpi > 0 ? dpi / 96.0 : 1;

    public static WindowPlacement? Capture(Window window)
    {
        var hwnd = new WindowInteropHelper(window).Handle;
        var placement = new NativePlacement { Length = Marshal.SizeOf<NativePlacement>() };
        var info = new MonitorInfo { Size = Marshal.SizeOf<MonitorInfo>() };
        var monitor = MonitorFromWindow(hwnd, 2);

        if (FullScreenWindow.GetIsFullScreen(window) || !GetWindowPlacement(hwnd, ref placement) ||
            !GetMonitorInfoW(monitor, ref info))
        {
            return null;
        }

        // 최대화·최소화 중에도 일반 창의 작업 영역 좌표를 사용한다.
        var rect = placement.NormalPosition;
        double scale = Scale(monitor);

        return new(
            rect.Left + info.Work.Left - info.Monitor.Left,
            rect.Top + info.Work.Top - info.Monitor.Top,
            (int)Math.Round((rect.Right - rect.Left) / scale),
            (int)Math.Round((rect.Bottom - rect.Top) / scale),
            window.WindowState == WindowState.Maximized ||
                (window.WindowState == WindowState.Minimized && (placement.Flags & 2) != 0));
    }

    internal static void LimitDialogHeight(Window dialog, Window target)
    {
        // 설정 창이 작업 영역보다 길어지면 제목은 고정하고 본문만 스크롤한다.
        var monitor = MonitorFromWindow(new WindowInteropHelper(target).Handle, 2);
        var info = new MonitorInfo { Size = Marshal.SizeOf<MonitorInfo>() };

        if (GetMonitorInfoW(monitor, ref info))
        {
            dialog.MaxHeight = Math.Floor((info.Work.Bottom - info.Work.Top) / Scale(monitor));
        }
    }

    internal static void Attach(Window window, WindowPlacement? saved)
    {
        // 창을 처음 표시하기 전에 대상 모니터의 최소 크기부터 정한다.
        var initial = saved is null ? default : new DwmNativeMethods.Rect
        {
            Left = saved.Left, Top = saved.Top, Right = saved.Left + saved.Width, Bottom = saved.Top + saved.Height
        };
        var first = MonitorFromRect(initial, 1);
        UpdateLimits(window, first, true);
        saved?.Restore(window);
        window.SourceInitialized += (_, _) =>
        {
            var hwnd = new WindowInteropHelper(window).Handle;

            void Update()
            {
                if (window.WindowState != WindowState.Minimized && !FullScreenWindow.GetIsFullScreen(window))
                {
                    UpdateLimits(window, MonitorFromWindow(hwnd, 2), false);
                }
            }

            window.LocationChanged += (_, _) => Update();
            window.DpiChanged += (_, _) => Update();
            window.StateChanged += (_, _) => Update();
            Update();
        };
    }

    private static void UpdateLimits(Window window, nint monitor, bool initial)
    {
        var info = new MonitorInfo { Size = Marshal.SizeOf<MonitorInfo>() };

        if (!GetMonitorInfoW(monitor, ref info))
        {
            return;
        }

        var work = info.Work;
        double scale = Scale(monitor);
        double width = Math.Floor((work.Right - work.Left) / scale);
        double height = Math.Floor((work.Bottom - work.Top) / scale);
        double minWidth = Math.Min(width, (double)Application.Current.FindResource("MainWindowMinWidth"));
        double minHeight = Math.Min(height, (double)Application.Current.FindResource("MainWindowMinHeight"));

        if (!Equals(window.Resources["MainWindowMinWidth"], minWidth))
        {
            window.Resources["MainWindowMinWidth"] = minWidth;
        }

        if (!Equals(window.Resources["MainWindowMinHeight"], minHeight))
        {
            window.Resources["MainWindowMinHeight"] = minHeight;
        }

        if (initial)
        {
            window.Width = Math.Min(width, window.Width);
            window.Height = Math.Min(height, window.Height);
        }
        else if (window.WindowState == WindowState.Normal)
        {
            if (window.Width > width)
                window.Width = width;

            if (window.Height > height)
                window.Height = height;
        }
    }

    private void Restore(Window window)
    {
        var bounds = new DwmNativeMethods.Rect { Left = Left, Top = Top, Right = Left + Width, Bottom = Top + Height };
        var monitor = MonitorFromRect(bounds, 0);
        var info = new MonitorInfo { Size = Marshal.SizeOf<MonitorInfo>() };
        bool center = monitor == 0;

        if (center)
        {
            monitor = MonitorFromRect(bounds, 1);
        }

        if (!GetMonitorInfoW(monitor, ref info))
        {
            return;
        }

        var work = info.Work;
        double scale = Scale(monitor);
        int width = (int)Math.Round(Math.Max(
            window.MinWidth * scale,
            Math.Min(Width * scale, work.Right - work.Left)));
        int height = (int)Math.Round(Math.Max(
            window.MinHeight * scale,
            Math.Min(Height * scale, work.Bottom - work.Top)));
        int x = center ? work.Left + (work.Right - work.Left - width) / 2 : Left;
        int y = center ? work.Top + (work.Bottom - work.Top - height) / 2 : Top;
        x = Math.Clamp(x, work.Left, Math.Max(work.Left, work.Right - width));
        y = Math.Clamp(y, work.Top, Math.Max(work.Top, work.Bottom - height));

        window.WindowStartupLocation = WindowStartupLocation.Manual;
        window.SourceInitialized += (_, _) =>
        {
            const uint keepOrderAndFocus = 0x0004 | 0x0010;

            if (SetWindowPos(new WindowInteropHelper(window).Handle, 0, x, y, width, height, keepOrderAndFocus) &&
                Maximized)
            {
                window.WindowState = WindowState.Maximized;
            }
        };
    }
}
